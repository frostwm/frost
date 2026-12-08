#include "frost/ipc.hpp"
#include "frost/log.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstring>
#include <string>
#include <string_view>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#include <utility>

namespace frost::ipc {

    namespace {

        constexpr size_t max_clients = 64;
        constexpr size_t max_request_bytes = size_t{64} * 1024;
        constexpr int client_timeout_ms = 5000;

    }

    struct Server::Client {
        Server* server = nullptr;
        uint64_t id = 0;
        UniqueFd fd;
        wl_event_source* fd_source = nullptr;
        wl_event_source* timeout_source = nullptr;
        std::string read_buf;
        std::string write_buf;
        size_t write_offset = 0;
        bool awaiting_async = false;
        std::move_only_function<void()> on_disconnect;

        Client() = default;
        ~Client() {
            if (timeout_source) {
                wl_event_source_remove(timeout_source);
            }
            if (fd_source) {
                wl_event_source_remove(fd_source);
            }
            fd.reset();
        }

        Client(const Client&) = delete;
        Client& operator=(const Client&) = delete;
        Client(Client&&) = delete;
        Client& operator=(Client&&) = delete;
    };

    void AsyncReply::operator()(std::string reply) const {
        if (m_server) {
            m_server->send_async_reply(m_client_id, std::move(reply));
        }
    }

    AsyncReply Request::make_async_reply() const noexcept {
        return {m_server, m_client_id};
    }

    void Request::set_async(std::move_only_function<void()> on_disconnect) {
        if (m_server) {
            m_server->begin_async(m_client_id, std::move(on_disconnect));
        }
    }

    Server::Server(wl_event_loop* event_loop, std::filesystem::path socket_path, RequestHandler handler)
        : m_event_loop(event_loop), m_handler(std::move(handler)), m_socket_path(std::move(socket_path)) {
        if (!m_event_loop || m_socket_path.empty() || !m_handler) {
            m_socket_path.clear();
            return;
        }

        sockaddr_un addr{};
        if (m_socket_path.native().size() >= sizeof(addr.sun_path)) {
            log_error("IPC socket path exceeds sun_path limit: '{}'", m_socket_path.c_str());
            m_socket_path.clear();
            return;
        }

        UniqueFd fd(socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0));
        if (!fd.valid()) {
            log_error("failed to create IPC socket: {}", std::strerror(errno));
            m_socket_path.clear();
            return;
        }

        ::unlink(m_socket_path.c_str());

        addr.sun_family = AF_UNIX;
        std::memcpy(addr.sun_path, m_socket_path.native().data(), m_socket_path.native().size());

        if (bind(fd.get(), reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) < 0) {
            log_error("failed to bind IPC socket '{}': {}", m_socket_path.c_str(), std::strerror(errno));
            m_socket_path.clear();
            return;
        }

        chmod(m_socket_path.c_str(), 0600);

        if (listen(fd.get(), 16) < 0) {
            log_error("failed to listen on IPC socket '{}': {}", m_socket_path.c_str(), std::strerror(errno));
            ::unlink(m_socket_path.c_str());
            m_socket_path.clear();
            return;
        }

        m_listen_source = wl_event_loop_add_fd(
            m_event_loop, fd.get(), WL_EVENT_READABLE,
            [](int, uint32_t, void* data) {
                static_cast<Server*>(data)->on_accept();
                return 0;
            },
            this);

        if (!m_listen_source) {
            log_error("failed to add IPC socket to event loop");
            ::unlink(m_socket_path.c_str());
            m_socket_path.clear();
            return;
        }

        m_listen_fd = std::move(fd);
    }

    Server::~Server() {
        while (!m_clients.empty()) {
            remove_client(m_clients.back().get());
        }
        if (m_listen_source) {
            wl_event_source_remove(m_listen_source);
        }
        m_listen_fd.reset();
        if (!m_socket_path.empty()) {
            ::unlink(m_socket_path.c_str());
        }
    }

    void Server::on_accept() {
        while (true) {
            UniqueFd client_fd(accept4(m_listen_fd.get(), nullptr, nullptr, SOCK_NONBLOCK | SOCK_CLOEXEC));
            if (!client_fd.valid()) {
                if (errno == EINTR) {
                    continue;
                }
                break;
            }

            if (m_clients.size() >= max_clients) {
                continue;
            }

            auto client = std::make_unique<Client>();
            client->server = this;
            client->id = m_next_client_id++;
            client->fd = std::move(client_fd);
            Client* raw_client = client.get();

            client->fd_source = wl_event_loop_add_fd(
                m_event_loop, client->fd.get(), WL_EVENT_READABLE,
                [](int, uint32_t mask, void* data) {
                    auto* c = static_cast<Client*>(data);
                    c->server->on_client_event(c, mask);
                    return 0;
                },
                raw_client);

            client->timeout_source = wl_event_loop_add_timer(
                m_event_loop,
                [](void* data) {
                    auto* c = static_cast<Client*>(data);
                    c->server->remove_client(c);
                    return 0;
                },
                raw_client);

            if (!client->fd_source || !client->timeout_source) {
                continue;
            }

            wl_event_source_timer_update(client->timeout_source, client_timeout_ms);
            m_clients.push_back(std::move(client));
        }
    }

    void Server::on_client_event(Client* client, uint32_t mask) {
        if (client->awaiting_async) {
            if ((mask & (WL_EVENT_ERROR | WL_EVENT_HANGUP)) != 0) {
                remove_client(client);
            }
            return;
        }

        bool eof = false;
        bool io_error = false;

        if (client->write_buf.empty() && (mask & WL_EVENT_READABLE) != 0) {
            std::array<char, 4096> tmp{};
            while (true) {
                const ssize_t n = recv(client->fd.get(), tmp.data(), tmp.size(), 0);
                if (n > 0) {
                    if (client->read_buf.size() + static_cast<size_t>(n) > max_request_bytes) {
                        client->write_buf = make_error("request too large");
                        client->write_buf.push_back('\n');
                        client->read_buf.clear();
                        break;
                    }
                    client->read_buf.append(tmp.data(), static_cast<size_t>(n));
                    if (client->read_buf.contains('\n')) {
                        break;
                    }
                    continue;
                }
                if (n == 0) {
                    eof = true;
                    break;
                }
                if (errno == EINTR) {
                    continue;
                }
                if (errno == EAGAIN || errno == EWOULDBLOCK) {
                    break;
                }
                io_error = true;
                break;
            }

            if (client->write_buf.empty()) {
                const size_t nl = client->read_buf.find('\n');
                if (nl != std::string::npos || (eof && !client->read_buf.empty())) {
                    std::string buf = std::exchange(client->read_buf, {});
                    std::string_view line =
                        (nl != std::string::npos) ? std::string_view(buf).substr(0, nl) : std::string_view(buf);
                    if (!line.empty() && line.back() == '\r') {
                        line.remove_suffix(1);
                    }
                    const uint64_t client_id = client->id;
                    Request req(*this, client_id);
                    auto reply = m_handler(req, line);
                    client = find_client(client_id);
                    if (!client) {
                        return;
                    }
                    if (reply) {
                        client->awaiting_async = false;
                        client->on_disconnect = nullptr;
                        client->write_buf = std::move(*reply);
                        client->write_buf.push_back('\n');
                    }
                }
            }
        }

        if (io_error || (mask & WL_EVENT_ERROR) != 0) {
            remove_client(client);
            return;
        }

        if (!client->write_buf.empty()) {
            queue_write(client, mask);
            return;
        }

        if (client->awaiting_async) {
            if ((mask & WL_EVENT_HANGUP) != 0) {
                remove_client(client);
            }
            return;
        }
        if (eof || (mask & WL_EVENT_HANGUP) != 0) {
            remove_client(client);
            return;
        }
        wl_event_source_timer_update(client->timeout_source, client_timeout_ms);
    }

    void Server::remove_client(Client* client) {
        auto it = std::ranges::find_if(m_clients, [client](const auto& c) { return c.get() == client; });
        if (it == m_clients.end()) {
            return;
        }
        auto removed = std::move(*it);
        m_clients.erase(it);
        auto on_disconnect = std::exchange(removed->on_disconnect, nullptr);
        removed.reset();
        if (on_disconnect) {
            on_disconnect();
        }
    }

    Server::Client* Server::find_client(uint64_t client_id) const noexcept {
        auto it = std::ranges::find(m_clients, client_id, [](const auto& c) { return c->id; });
        return it != m_clients.end() ? it->get() : nullptr;
    }

    void Server::begin_async(uint64_t client_id, std::move_only_function<void()> on_disconnect) {
        Client* client = find_client(client_id);
        if (!client) {
            return;
        }
        client->awaiting_async = true;
        client->on_disconnect = std::move(on_disconnect);
        wl_event_source_fd_update(client->fd_source, 0);
        wl_event_source_timer_update(client->timeout_source, 0);
    }

    void Server::send_async_reply(uint64_t client_id, std::string reply) {
        Client* client = find_client(client_id);
        if (!client || !client->awaiting_async) {
            return;
        }
        client->awaiting_async = false;
        client->on_disconnect = nullptr;
        client->write_buf = std::move(reply);
        client->write_buf.push_back('\n');
        queue_write(client, 0);
    }

    void Server::queue_write(Client* client, uint32_t mask) {
        if (!flush_write(client) || client->write_buf.empty() || (mask & WL_EVENT_HANGUP) != 0) {
            remove_client(client);
            return;
        }
        wl_event_source_fd_update(client->fd_source, WL_EVENT_WRITABLE);
        wl_event_source_timer_update(client->timeout_source, client_timeout_ms);
    }

    bool Server::flush_write(Client* client) {
        while (client->write_offset < client->write_buf.size()) {
            const char* ptr = client->write_buf.data() + client->write_offset;
            const size_t remaining = client->write_buf.size() - client->write_offset;
            const ssize_t n = send(client->fd.get(), ptr, remaining, MSG_NOSIGNAL);
            if (n > 0) {
                client->write_offset += static_cast<size_t>(n);
                continue;
            }
            if (n < 0 && errno == EINTR) {
                continue;
            }
            if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
                return true;
            }
            return false;
        }

        client->write_buf.clear();
        client->write_offset = 0;
        return true;
    }

}
