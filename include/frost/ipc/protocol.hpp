#pragma once

#include <nlohmann/json.hpp>

#include <format>
#include <string>
#include <string_view>
#include <sys/types.h>
#include <unistd.h>
#include <utility>

namespace frost::ipc {

    inline constexpr const char* socket_env = "FROST_SOCKET";
    inline constexpr std::string_view socket_prefix = "frost.";
    inline constexpr std::string_view socket_suffix = ".sock";

    inline constexpr std::string_view key_cmd = "cmd";
    inline constexpr std::string_view key_ok = "ok";
    inline constexpr std::string_view key_data = "data";
    inline constexpr std::string_view key_error = "error";

    class UniqueFd {
    public:
        UniqueFd() = default;
        explicit UniqueFd(int fd) noexcept : m_fd(fd) {}
        ~UniqueFd() { reset(); }

        UniqueFd(const UniqueFd&) = delete;
        UniqueFd& operator=(const UniqueFd&) = delete;

        UniqueFd(UniqueFd&& other) noexcept : m_fd(std::exchange(other.m_fd, -1)) {}
        UniqueFd& operator=(UniqueFd&& other) noexcept {
            if (this != &other) {
                reset(std::exchange(other.m_fd, -1));
            }
            return *this;
        }

        [[nodiscard]] bool valid() const noexcept { return m_fd >= 0; }
        [[nodiscard]] int get() const noexcept { return m_fd; }

        void reset(int fd = -1) noexcept {
            if (m_fd == fd) {
                return;
            }
            if (m_fd >= 0) {
                close(m_fd);
            }
            m_fd = fd;
        }

        [[nodiscard]] int release() noexcept { return std::exchange(m_fd, -1); }

    private:
        int m_fd = -1;
    };

    [[nodiscard]] inline std::string make_socket_name(std::string_view wayland_display, pid_t pid) {
        return std::format("{}{}.{}{}", socket_prefix, wayland_display, pid, socket_suffix);
    }

    [[nodiscard]] inline bool is_socket_name(std::string_view name) noexcept {
        return name.size() > (socket_prefix.size() + socket_suffix.size()) && name.starts_with(socket_prefix) &&
               name.ends_with(socket_suffix);
    }

    [[nodiscard]] inline std::string dump_json(const nlohmann::json& val) {
        return val.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
    }

    [[nodiscard]] inline std::string make_request(std::string_view cmd) {
        return dump_json(nlohmann::json{{key_cmd, cmd}});
    }

    [[nodiscard]] inline std::string make_ok(const nlohmann::json& data) {
        return dump_json(nlohmann::json{{key_ok, true}, {key_data, data}});
    }

    [[nodiscard]] inline std::string make_error(std::string_view message) {
        return dump_json(nlohmann::json{{key_ok, false}, {key_error, message}});
    }

}
