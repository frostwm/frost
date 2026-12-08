#pragma once

#include "frost/ipc/protocol.hpp"
#include "frost/wlroots.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace frost {

    class Compositor;

    namespace ipc {

        class Server;

        class AsyncReply {
        public:
            AsyncReply() = default;
            void operator()(std::string reply) const;

        private:
            friend class Request;
            AsyncReply(Server* server, uint64_t client_id) noexcept : m_server(server), m_client_id(client_id) {}

            Server* m_server = nullptr;
            uint64_t m_client_id = 0;
        };

        class Request {
        public:
            [[nodiscard]] AsyncReply make_async_reply() const noexcept;
            void set_async(std::move_only_function<void()> on_disconnect);

        private:
            friend class Server;
            Request(Server& server, uint64_t client_id) noexcept : m_server(&server), m_client_id(client_id) {}

            Server* m_server = nullptr;
            uint64_t m_client_id = 0;
        };

        class Server {
        public:
            using RequestHandler = std::move_only_function<std::optional<std::string>(Request&, std::string_view)>;

            Server(Compositor& compositor, std::string_view wayland_display);
            Server(wl_event_loop* event_loop, std::filesystem::path socket_path, RequestHandler handler);
            ~Server();

            Server(const Server&) = delete;
            Server& operator=(const Server&) = delete;
            Server(Server&&) = delete;
            Server& operator=(Server&&) = delete;

            [[nodiscard]] bool is_running() const noexcept { return m_listen_fd.valid(); }
            [[nodiscard]] const std::filesystem::path& socket_path() const noexcept { return m_socket_path; }

        private:
            friend class AsyncReply;
            friend class Request;
            struct Client;

            void on_accept();
            void on_client_event(Client* client, uint32_t mask);
            void remove_client(Client* client);
            [[nodiscard]] Client* find_client(uint64_t client_id) const noexcept;
            void begin_async(uint64_t client_id, std::move_only_function<void()> on_disconnect);
            void send_async_reply(uint64_t client_id, std::string reply);
            void queue_write(Client* client, uint32_t mask);
            bool flush_write(Client* client);

            wl_event_loop* m_event_loop = nullptr;
            RequestHandler m_handler;
            std::filesystem::path m_socket_path;
            UniqueFd m_listen_fd;
            wl_event_source* m_listen_source = nullptr;
            uint64_t m_next_client_id = 1;
            std::vector<std::unique_ptr<Client>> m_clients;
        };

    }

}
