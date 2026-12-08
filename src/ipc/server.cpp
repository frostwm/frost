#include "frost/ipc.hpp"
#include "frost/compositor.hpp"
#include "frost/layer.hpp"
#include "frost/log.hpp"
#include "frost/output.hpp"
#include "frost/util.hpp"
#include "frost/window.hpp"
#include "frost/workspace.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#include <utility>
#include <vector>

namespace frost::ipc {

    using nlohmann::json;

    namespace {

        constexpr size_t max_clients = 64;
        constexpr size_t max_request_bytes = size_t{64} * 1024;
        constexpr int client_timeout_ms = 5000;

        std::string dump_json(const json& val) {
            return val.dump(-1, ' ', false, json::error_handler_t::replace);
        }

        std::string make_ok(const json& data) {
            return dump_json(json{{"ok", true}, {"data", data}});
        }

        std::string make_error(std::string_view message) {
            return dump_json(json{{"ok", false}, {"error", message}});
        }

        json output_to_json(const Output* output, const Compositor& compositor) {
            const wlr_output* raw = output->raw();
            const wlr_box box = output->layout_box();
            const bool enabled = output->is_enabled();

            json physical_size = nullptr;
            if (raw->phys_width > 0 && raw->phys_height > 0) {
                physical_size = json::array({raw->phys_width, raw->phys_height});
            }

            json logical = nullptr;
            if (enabled && box.width > 0 && box.height > 0) {
                logical = {
                    {"x", box.x},           {"y", box.y},          {"width", box.width},
                    {"height", box.height}, {"scale", raw->scale}, {"transform", output_transform_name(raw->transform)},
                };
            }

            json modes = json::array();
            std::optional<size_t> current_mode;
            wlr_output_mode* mode = nullptr;
            wl_list_for_each(mode, &raw->modes, link) {
                if (enabled && mode == raw->current_mode) {
                    current_mode = modes.size();
                }
                modes.push_back({
                    {"width", mode->width},
                    {"height", mode->height},
                    {"refresh_mhz", mode->refresh},
                    {"preferred", mode->preferred},
                });
            }

            return {
                {"name", raw->name ? raw->name : ""},
                {"make", raw->make ? raw->make : ""},
                {"model", raw->model ? raw->model : ""},
                {"serial", (raw->serial && *raw->serial != '\0') ? json(raw->serial) : json(nullptr)},
                {"physical_size", std::move(physical_size)},
                {"enabled", enabled},
                {"focused", output == compositor.focused_output()},
                {"logical", std::move(logical)},
                {"modes", std::move(modes)},
                {"current_mode", current_mode ? json(*current_mode) : json(nullptr)},
            };
        }

        json workspace_to_json(const Workspace* ws, const Output* output, const Output* focused_output) {
            const wlr_output* raw = output->raw();
            const bool active = &output->active_workspace() == ws;
            return {
                {"id", ws->id()},
                {"output", raw->name ? raw->name : ""},
                {"active", active},
                {"focused", active && output == focused_output},
                {"urgent", ws->is_urgent()},
                {"window_count", ws->windows().size()},
            };
        }

        json window_to_json(const Window* window, const Window* focused_window) {
            const Workspace* ws = window->workspace();
            const Output* out = window->output();
            const wlr_box box = window->visible_box();
            const std::optional<pid_t> pid = window->pid();

            return {
                {"id", window->id()},
                {"title", window->title()},
                {"app_id", window->app_id()},
                {"pid", pid ? json(*pid) : json(nullptr)},
                {"output", out ? json(out->raw()->name ? out->raw()->name : "") : json(nullptr)},
                {"workspace_id", ws ? json(ws->id()) : json(nullptr)},
                {"focused", window == focused_window},
                {"floating", window->is_floating()},
                {"maximized", window->is_maximized()},
                {"fullscreen", window->is_fullscreen()},
                {"urgent", window->is_urgent()},
                {"xwayland", window->xwayland_surface() != nullptr},
                {"geometry", {{"x", box.x}, {"y", box.y}, {"width", box.width}, {"height", box.height}}},
            };
        }

        [[nodiscard]] constexpr std::string_view layer_name(zwlr_layer_shell_v1_layer layer) noexcept {
            switch (layer) {
                case ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND:
                    return "background";
                case ZWLR_LAYER_SHELL_V1_LAYER_BOTTOM:
                    return "bottom";
                case ZWLR_LAYER_SHELL_V1_LAYER_TOP:
                    return "top";
                case ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY:
                    return "overlay";
            }
            return "top";
        }

        [[nodiscard]] constexpr std::string_view
        keyboard_interactivity_name(zwlr_layer_surface_v1_keyboard_interactivity mode) noexcept {
            switch (mode) {
                case ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE:
                    return "none";
                case ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE:
                    return "exclusive";
                case ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_ON_DEMAND:
                    return "on-demand";
            }
            return "none";
        }

        json layer_to_json(const Layer* layer) {
            const wlr_layer_surface_v1* raw = layer->raw();
            const wlr_output* out_raw = layer->output().raw();
            const wlr_surface* surf = layer->surface();

            int x = 0;
            int y = 0;
            if (const scene::Tree* tree = layer->scene_tree(); tree && !tree->coords(x, y)) {
                x = 0;
                y = 0;
            }
            const int width =
                (surf && surf->current.width > 0) ? surf->current.width : static_cast<int>(raw->current.actual_width);
            const int height = (surf && surf->current.height > 0) ? surf->current.height
                                                                  : static_cast<int>(raw->current.actual_height);

            return {
                {"namespace", raw->_namespace ? raw->_namespace : ""},
                {"output", out_raw->name ? out_raw->name : ""},
                {"layer", layer_name(layer->layer())},
                {"keyboard_interactivity", keyboard_interactivity_name(raw->current.keyboard_interactive)},
                {"exclusive_zone", layer->exclusive_zone()},
                {"geometry", {{"x", x}, {"y", y}, {"width", width}, {"height", height}}},
            };
        }

    }

    struct Server::Client {
        Server* server = nullptr;
        int fd = -1;
        wl_event_source* fd_source = nullptr;
        wl_event_source* timeout_source = nullptr;
        std::string read_buf;
        std::string write_buf;
        size_t write_offset = 0;
        bool awaiting_async = false;

        Client() = default;
        ~Client() {
            if (timeout_source) {
                wl_event_source_remove(timeout_source);
            }
            if (fd_source) {
                wl_event_source_remove(fd_source);
            }
            if (fd >= 0) {
                close(fd);
            }
        }

        Client(const Client&) = delete;
        Client& operator=(const Client&) = delete;
        Client(Client&&) = delete;
        Client& operator=(Client&&) = delete;
    };

    Server::Server(Compositor& compositor, std::string_view wayland_display) : m_compositor(compositor) {
        const char* runtime_dir = std::getenv("XDG_RUNTIME_DIR");
        if (!runtime_dir || *runtime_dir == '\0') {
            log_error("IPC disabled: XDG_RUNTIME_DIR is not set");
            return;
        }

        m_socket_path = std::filesystem::path(runtime_dir) / std::format("frost.{}.{}.sock", wayland_display, getpid());

        sockaddr_un addr{};
        if (m_socket_path.native().size() >= sizeof(addr.sun_path)) {
            log_error("IPC socket path exceeds sun_path limit: '{}'", m_socket_path.c_str());
            m_socket_path.clear();
            return;
        }

        const int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
        if (fd < 0) {
            log_error("failed to create IPC socket: {}", std::strerror(errno));
            m_socket_path.clear();
            return;
        }

        ::unlink(m_socket_path.c_str());

        addr.sun_family = AF_UNIX;
        std::memcpy(addr.sun_path, m_socket_path.native().data(), m_socket_path.native().size());

        if (bind(fd, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) < 0) {
            log_error("failed to bind IPC socket '{}': {}", m_socket_path.c_str(), std::strerror(errno));
            close(fd);
            m_socket_path.clear();
            return;
        }

        chmod(m_socket_path.c_str(), 0600);

        if (listen(fd, 16) < 0) {
            log_error("failed to listen on IPC socket '{}': {}", m_socket_path.c_str(), std::strerror(errno));
            close(fd);
            ::unlink(m_socket_path.c_str());
            m_socket_path.clear();
            return;
        }

        wl_event_loop* event_loop = wl_display_get_event_loop(m_compositor.display());
        m_listen_fd = fd;
        m_listen_source = wl_event_loop_add_fd(
            event_loop, m_listen_fd, WL_EVENT_READABLE,
            [](int, uint32_t, void* data) {
                static_cast<Server*>(data)->on_accept();
                return 0;
            },
            this);

        if (!m_listen_source) {
            log_error("failed to add IPC socket to event loop");
            close(m_listen_fd);
            m_listen_fd = -1;
            ::unlink(m_socket_path.c_str());
            m_socket_path.clear();
        }
    }

    Server::~Server() {
        if (m_pick_client) {
            m_pick_client = nullptr;
            m_compositor.cancel_window_pick();
        }
        m_clients.clear();
        if (m_listen_source) {
            wl_event_source_remove(m_listen_source);
        }
        if (m_listen_fd >= 0) {
            close(m_listen_fd);
        }
        if (!m_socket_path.empty()) {
            ::unlink(m_socket_path.c_str());
        }
    }

    void Server::on_accept() {
        wl_event_loop* event_loop = wl_display_get_event_loop(m_compositor.display());

        while (true) {
            const int client_fd = accept4(m_listen_fd, nullptr, nullptr, SOCK_NONBLOCK | SOCK_CLOEXEC);
            if (client_fd < 0) {
                if (errno == EINTR) {
                    continue;
                }
                break;
            }

            if (m_clients.size() >= max_clients) {
                close(client_fd);
                continue;
            }

            auto client = std::make_unique<Client>();
            client->server = this;
            client->fd = client_fd;
            Client* raw_client = client.get();

            client->fd_source = wl_event_loop_add_fd(
                event_loop, client_fd, WL_EVENT_READABLE,
                [](int, uint32_t mask, void* data) {
                    auto* c = static_cast<Client*>(data);
                    c->server->on_client_event(c, mask);
                    return 0;
                },
                raw_client);

            client->timeout_source = wl_event_loop_add_timer(
                event_loop,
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
                const ssize_t n = recv(client->fd, tmp.data(), tmp.size(), 0);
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
                std::optional<std::string_view> line;
                if (const size_t nl = client->read_buf.find('\n'); nl != std::string::npos) {
                    line = std::string_view(client->read_buf).substr(0, nl);
                } else if (eof && !client->read_buf.empty()) {
                    line = std::string_view(client->read_buf);
                }
                if (line) {
                    if (!line->empty() && line->back() == '\r') {
                        line->remove_suffix(1);
                    }
                    if (auto reply = handle_request(client, *line)) {
                        client->write_buf = std::move(*reply);
                        client->write_buf.push_back('\n');
                    }
                    client->read_buf.clear();
                }
            }
        }

        if (io_error || (mask & WL_EVENT_ERROR) != 0) {
            remove_client(client);
            return;
        }

        if (!client->write_buf.empty()) {
            if (!flush_write(client) || client->write_buf.empty() || (mask & WL_EVENT_HANGUP) != 0) {
                remove_client(client);
                return;
            }
            wl_event_source_fd_update(client->fd_source, WL_EVENT_WRITABLE);
            wl_event_source_timer_update(client->timeout_source, client_timeout_ms);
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
        if (m_pick_client == client) {
            m_pick_client = nullptr;
            m_compositor.cancel_window_pick();
        }
        erase_unique_ptr(m_clients, client);
    }

    void Server::finish_pick(const Window* window) {
        Client* client = std::exchange(m_pick_client, nullptr);
        if (!client) {
            return;
        }

        client->awaiting_async = false;
        if (window && window->is_mapped()) {
            client->write_buf = make_ok(window_to_json(window, m_compositor.focused_window()));
        } else {
            client->write_buf = make_ok(json(nullptr));
        }
        client->write_buf.push_back('\n');

        if (!flush_write(client) || client->write_buf.empty()) {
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
            const ssize_t n = send(client->fd, ptr, remaining, MSG_NOSIGNAL);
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

    std::optional<std::string> Server::handle_request(Client* client, std::string_view line) {
        try {
            const json req = json::parse(line);
            if (!req.is_object()) {
                return make_error("request must be a JSON object");
            }
            auto cmd_it = req.find("cmd");
            if (cmd_it == req.end() || !cmd_it->is_string()) {
                return make_error("missing or invalid 'cmd' field");
            }

            const std::string& cmd = cmd_it->get_ref<const std::string&>();
            if (cmd == "outputs") {
                json list = json::array();
                for (const auto& out : m_compositor.outputs()) {
                    list.push_back(output_to_json(out.get(), m_compositor));
                }
                return make_ok(list);
            }
            if (cmd == "workspaces") {
                const Output* focused_output = m_compositor.focused_output();
                json list = json::array();
                std::vector<const Workspace*> sorted;
                for (const auto& out : m_compositor.outputs()) {
                    if (out->is_config_disabled()) {
                        continue;
                    }
                    sorted.clear();
                    sorted.reserve(out->workspaces().size());
                    for (const auto& ws : out->workspaces()) {
                        sorted.push_back(ws.get());
                    }
                    std::ranges::sort(sorted, {}, &Workspace::id);
                    for (const Workspace* ws : sorted) {
                        list.push_back(workspace_to_json(ws, out.get(), focused_output));
                    }
                }
                return make_ok(list);
            }
            if (cmd == "windows") {
                const Window* focused_window = m_compositor.focused_window();
                json list = json::array();
                for (const auto& win : m_compositor.windows()) {
                    if (!win->is_mapped()) {
                        continue;
                    }
                    list.push_back(window_to_json(win.get(), focused_window));
                }
                return make_ok(list);
            }
            if (cmd == "layers") {
                json list = json::array();
                for (const auto& out : m_compositor.outputs()) {
                    if (out->is_config_disabled()) {
                        continue;
                    }
                    for (const auto& layer : out->layers()) {
                        if (!layer->is_mapped()) {
                            continue;
                        }
                        list.push_back(layer_to_json(layer.get()));
                    }
                }
                return make_ok(list);
            }
            if (cmd == "pick-window") {
                if (m_pick_client || m_compositor.is_picking_window()) {
                    return make_error("window pick already in progress");
                }
                if (m_compositor.is_session_locked()) {
                    return make_error("cannot pick window while session is locked");
                }
                if (!m_compositor.start_window_pick([this](const Window* window) { finish_pick(window); })) {
                    return make_error("cannot start window pick");
                }
                client->awaiting_async = true;
                m_pick_client = client;
                wl_event_source_fd_update(client->fd_source, 0);
                wl_event_source_timer_update(client->timeout_source, 0);
                return std::nullopt;
            }
            if (cmd == "version") {
                return make_ok(json{{"version", FROST_VERSION}});
            }

            return make_error(std::format("unknown command '{}'", cmd));
        } catch (const std::exception& e) {
            return make_error(std::format("invalid JSON request: {}", e.what()));
        }
    }

}
