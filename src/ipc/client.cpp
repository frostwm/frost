#include "frost/ipc/protocol.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <format>
#include <optional>
#include <print>
#include <span>
#include <string>
#include <string_view>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <utility>
#include <vector>

namespace {

    using frost::ipc::dump_json;
    using frost::ipc::is_socket_name;
    using frost::ipc::key_data;
    using frost::ipc::key_error;
    using frost::ipc::key_ok;
    using frost::ipc::make_request;
    using frost::ipc::socket_env;
    using frost::ipc::UniqueFd;
    using nlohmann::json;

    constexpr size_t max_response_bytes = size_t{16} * 1024 * 1024;
    constexpr timeval io_timeout{.tv_sec = 5, .tv_usec = 0};

    UniqueFd connect_unix(const std::filesystem::path& path, std::string& error) {
        sockaddr_un addr{};
        if (path.native().size() >= sizeof(addr.sun_path)) {
            error = "socket path exceeds sun_path limit";
            return {};
        }

        UniqueFd sock(socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0));
        if (!sock.valid()) {
            error = std::strerror(errno);
            return {};
        }

        setsockopt(sock.get(), SOL_SOCKET, SO_RCVTIMEO, &io_timeout, sizeof(io_timeout));
        setsockopt(sock.get(), SOL_SOCKET, SO_SNDTIMEO, &io_timeout, sizeof(io_timeout));

        addr.sun_family = AF_UNIX;
        std::memcpy(addr.sun_path, path.native().data(), path.native().size());

        if (connect(sock.get(), reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) < 0) {
            error = std::strerror(errno);
            return {};
        }

        return sock;
    }

    UniqueFd resolve_and_connect(std::string& error) {
        if (const char* env_sock = std::getenv(socket_env); env_sock && *env_sock != '\0') {
            return connect_unix(std::filesystem::path(env_sock), error);
        }

        const char* runtime_dir = std::getenv("XDG_RUNTIME_DIR");
        if (!runtime_dir || *runtime_dir == '\0') {
            error = std::format("{} and XDG_RUNTIME_DIR are not set", socket_env);
            return {};
        }

        std::vector<std::pair<UniqueFd, std::filesystem::path>> live;
        std::error_code ec;
        for (const auto& entry : std::filesystem::directory_iterator(runtime_dir, ec)) {
            const auto name = entry.path().filename().string();
            if (!is_socket_name(name)) {
                continue;
            }
            if (!std::filesystem::is_socket(entry.status(ec))) {
                continue;
            }
            std::string ignore;
            UniqueFd fd = connect_unix(entry.path(), ignore);
            if (fd.valid()) {
                live.emplace_back(std::move(fd), entry.path());
            }
        }

        if (live.empty()) {
            error = std::format("no running Frost IPC socket found (set {})", socket_env);
            return {};
        }
        if (live.size() > 1) {
            error = std::format("multiple Frost instances running (set {}):", socket_env);
            for (const auto& [_, path] : live) {
                error.append("\n  ");
                error.append(path.string());
            }
            return {};
        }

        return std::move(live.front().first);
    }

    bool write_all(int fd, std::string_view data, std::string& error) {
        size_t sent = 0;
        while (sent < data.size()) {
            const ssize_t n = send(fd, data.data() + sent, data.size() - sent, MSG_NOSIGNAL);
            if (n < 0) {
                if (errno == EINTR) {
                    continue;
                }
                error = std::strerror(errno);
                return false;
            }
            sent += static_cast<size_t>(n);
        }
        return true;
    }

    std::optional<std::string> read_line(int fd, std::string& error) {
        std::string buf;
        std::array<char, 4096> tmp{};
        while (true) {
            const ssize_t n = recv(fd, tmp.data(), tmp.size(), 0);
            if (n < 0) {
                if (errno == EINTR) {
                    continue;
                }
                error = std::strerror(errno);
                return std::nullopt;
            }
            if (n == 0) {
                break;
            }
            if (buf.size() + static_cast<size_t>(n) > max_response_bytes) {
                error = "IPC response exceeded size limit";
                return std::nullopt;
            }
            buf.append(tmp.data(), static_cast<size_t>(n));
            if (const size_t nl = buf.find('\n'); nl != std::string::npos) {
                buf.resize(nl);
                return buf;
            }
        }
        if (buf.empty()) {
            error = "unexpected EOF from IPC server";
            return std::nullopt;
        }
        return buf;
    }

    std::string_view get_string(const json& obj, std::string_view key, std::string_view fallback = {}) {
        auto it = obj.find(key);
        if (it != obj.end() && it->is_string()) {
            return it->get_ref<const std::string&>();
        }
        return fallback;
    }

    bool get_bool(const json& obj, std::string_view key, bool fallback = false) {
        auto it = obj.find(key);
        if (it != obj.end() && it->is_boolean()) {
            return it->get<bool>();
        }
        return fallback;
    }

    std::optional<int64_t> get_int(const json& obj, std::string_view key) {
        auto it = obj.find(key);
        if (it != obj.end() && it->is_number_integer()) {
            return it->get<int64_t>();
        }
        return std::nullopt;
    }

    std::optional<double> get_number(const json& obj, std::string_view key) {
        auto it = obj.find(key);
        if (it != obj.end() && it->is_number()) {
            return it->get<double>();
        }
        return std::nullopt;
    }

    void print_output(const json& out) {
        const std::string_view name = get_string(out, "name");
        std::string hw;
        for (const std::string_view part :
             {get_string(out, "make"), get_string(out, "model"), get_string(out, "serial")}) {
            if (!part.empty()) {
                if (!hw.empty()) {
                    hw.push_back(' ');
                }
                hw.append(part);
            }
        }

        std::string flags;
        if (get_bool(out, "focused")) {
            flags.append(" [focused]");
        }
        if (!get_bool(out, "enabled", true)) {
            flags.append(" [disabled]");
        }

        if (hw.empty()) {
            std::println("Output \"{}\"{}", name, flags);
        } else {
            std::println("Output \"{}\" ({}){}", name, hw, flags);
        }

        const auto modes_it = out.find("modes");
        const bool has_modes = modes_it != out.end() && modes_it->is_array() && !modes_it->empty();
        const std::optional<int64_t> cur_idx = get_int(out, "current_mode");

        if (has_modes && cur_idx && *cur_idx >= 0 && std::cmp_less(*cur_idx, modes_it->size())) {
            const auto& m = (*modes_it)[static_cast<size_t>(*cur_idx)];
            if (m.is_object()) {
                const int64_t w = get_int(m, "width").value_or(0);
                const int64_t h = get_int(m, "height").value_or(0);
                const int64_t refresh = get_int(m, "refresh_mhz").value_or(0);
                if (refresh > 0) {
                    std::println("  Current mode: {}x{} @ {:.3f} Hz", w, h, static_cast<double>(refresh) / 1000.0);
                } else {
                    std::println("  Current mode: {}x{}", w, h);
                }
            }
        }

        const auto logical_it = out.find("logical");
        const bool has_logical = logical_it != out.end() && logical_it->is_object();

        if (has_logical) {
            const auto& logical = *logical_it;
            std::println("  Logical position: {}, {}", get_int(logical, "x").value_or(0),
                         get_int(logical, "y").value_or(0));
            std::println("  Logical size: {}x{}", get_int(logical, "width").value_or(0),
                         get_int(logical, "height").value_or(0));
        }

        if (auto it = out.find("physical_size"); it != out.end() && it->is_array() && it->size() == 2 &&
                                                 (*it)[0].is_number_integer() && (*it)[1].is_number_integer()) {
            std::println("  Physical size: {}x{} mm", (*it)[0].get<int64_t>(), (*it)[1].get<int64_t>());
        }

        if (has_logical) {
            const auto& logical = *logical_it;
            std::println("  Scale: {:g}", get_number(logical, "scale").value_or(1.0));
            std::println("  Transform: {}", get_string(logical, "transform", "normal"));
            if (const auto vrr_it = out.find("vrr_enabled"); vrr_it != out.end() && vrr_it->is_boolean()) {
                std::println("  Variable refresh rate: {}", vrr_it->get<bool>() ? "enabled" : "disabled");
            }
        }

        if (has_modes) {
            std::println("  Available modes:");
            for (size_t i = 0; i < modes_it->size(); ++i) {
                const auto& m = (*modes_it)[i];
                if (!m.is_object()) {
                    continue;
                }
                const int64_t w = get_int(m, "width").value_or(0);
                const int64_t h = get_int(m, "height").value_or(0);
                const int64_t refresh = get_int(m, "refresh_mhz").value_or(0);
                const bool is_cur = cur_idx && std::cmp_equal(i, *cur_idx);
                const bool is_pref = get_bool(m, "preferred");

                std::string_view suffix;
                if (is_cur && is_pref) {
                    suffix = " (current, preferred)";
                } else if (is_cur) {
                    suffix = " (current)";
                } else if (is_pref) {
                    suffix = " (preferred)";
                }

                if (refresh > 0) {
                    std::println("    {}x{}@{:.3f}{}", w, h, static_cast<double>(refresh) / 1000.0, suffix);
                } else {
                    std::println("    {}x{}{}", w, h, suffix);
                }
            }
        }
    }

    void print_workspaces(const json& workspaces) {
        std::optional<std::string_view> current_output;
        for (const auto& ws : workspaces) {
            if (!ws.is_object()) {
                continue;
            }
            const std::string_view output = get_string(ws, "output");
            if (!current_output || *current_output != output) {
                if (current_output) {
                    std::println("");
                }
                std::println("Output \"{}\"", output);
                current_output = output;
            }

            const int64_t id = get_int(ws, "id").value_or(0);
            const bool active = get_bool(ws, "active");
            const bool focused = get_bool(ws, "focused");
            const bool urgent = get_bool(ws, "urgent");
            const int64_t windows = get_int(ws, "window_count").value_or(0);

            std::string line = std::format("  {} {}", active ? "*" : " ", id);
            if (windows == 1) {
                line.append(" (1 window)");
            } else if (windows > 1) {
                line.append(std::format(" ({} windows)", windows));
            }
            if (focused) {
                line.append(" [focused]");
            }
            if (urgent) {
                line.append(" [urgent]");
            }
            std::println("{}", line);
        }

        if (!current_output) {
            std::println("No workspaces.");
        }
    }

    void print_geometry(const json& obj) {
        if (const auto it = obj.find("geometry"); it != obj.end() && it->is_object()) {
            const auto& geo = *it;
            std::println("  Geometry: {}x{} at {}, {}", get_int(geo, "width").value_or(0),
                         get_int(geo, "height").value_or(0), get_int(geo, "x").value_or(0),
                         get_int(geo, "y").value_or(0));
        }
    }

    template <typename Printer>
    void print_list(const json& items, std::string_view empty_msg, Printer print_item) {
        bool first = true;
        for (const auto& item : items) {
            if (!item.is_object()) {
                continue;
            }
            if (!first) {
                std::println("");
            }
            first = false;
            print_item(item);
        }
        if (first) {
            std::println("{}", empty_msg);
        }
    }

    void print_window(const json& win) {
        std::string flags;
        if (get_bool(win, "focused")) {
            flags.append(" [focused]");
        }
        if (get_bool(win, "floating")) {
            flags.append(" [floating]");
        }
        if (get_bool(win, "maximized")) {
            flags.append(" [maximized]");
        }
        if (get_bool(win, "fullscreen")) {
            flags.append(" [fullscreen]");
        }
        if (get_bool(win, "urgent")) {
            flags.append(" [urgent]");
        }
        if (get_bool(win, "xwayland")) {
            flags.append(" [xwayland]");
        }

        std::println("Window ID {}{}", get_int(win, "id").value_or(0), flags);
        std::println("  Title: \"{}\"", get_string(win, "title"));
        std::println("  App ID: \"{}\"", get_string(win, "app_id"));
        if (const auto pid = get_int(win, "pid")) {
            std::println("  PID: {}", *pid);
        }
        if (const auto it = win.find("output"); it != win.end() && it->is_string()) {
            std::println("  Output: \"{}\"", it->get_ref<const std::string&>());
        }
        if (const auto ws = get_int(win, "workspace_id")) {
            std::println("  Workspace: {}", *ws);
        }
        print_geometry(win);
    }

    void print_layer(const json& layer) {
        std::println("Layer surface \"{}\"", get_string(layer, "namespace"));
        std::println("  Output: \"{}\"", get_string(layer, "output"));
        std::println("  Layer: {}", get_string(layer, "layer", "top"));
        std::println("  Keyboard interactivity: {}", get_string(layer, "keyboard_interactivity", "none"));
        if (const auto zone = get_int(layer, "exclusive_zone")) {
            std::println("  Exclusive zone: {}", *zone);
        }
        print_geometry(layer);
    }

    bool format_outputs(const json& data) {
        if (!data.is_array()) {
            return false;
        }
        print_list(data, "No outputs.", print_output);
        return true;
    }

    bool format_workspaces(const json& data) {
        if (!data.is_array()) {
            return false;
        }
        print_workspaces(data);
        return true;
    }

    bool format_windows(const json& data) {
        if (!data.is_array()) {
            return false;
        }
        print_list(data, "No windows.", print_window);
        return true;
    }

    bool format_layers(const json& data) {
        if (!data.is_array()) {
            return false;
        }
        print_list(data, "No layers.", print_layer);
        return true;
    }

    bool format_pick_window(const json& data) {
        if (!data.is_null() && !data.is_object()) {
            return false;
        }
        if (data.is_null()) {
            std::println("No window picked.");
        } else {
            print_window(data);
        }
        return true;
    }

    bool format_version(const json& data) {
        if (!data.is_object()) {
            return false;
        }
        const std::string_view version = get_string(data, "version");
        if (version.empty()) {
            return false;
        }
        std::println("frost {}", version);
        return true;
    }

    using FormatFn = bool (*)(const json& data);

    struct CommandSpec {
        std::string_view name;
        std::string_view description;
        bool blocking_wait = false;
        FormatFn format = nullptr;
    };

    constexpr std::array commands = {
        CommandSpec{.name = "outputs", .description = "List outputs", .format = format_outputs},
        CommandSpec{.name = "workspaces", .description = "List workspaces", .format = format_workspaces},
        CommandSpec{.name = "windows", .description = "List windows", .format = format_windows},
        CommandSpec{.name = "layers", .description = "List layers", .format = format_layers},
        CommandSpec{
            .name = "pick-window",
            .description = "Pick a window interactively",
            .blocking_wait = true,
            .format = format_pick_window,
        },
        CommandSpec{.name = "version", .description = "Show compositor version", .format = format_version},
    };

    void print_usage(std::string_view prog) {
        constexpr size_t width =
            std::ranges::max(commands, {}, [](const CommandSpec& s) { return s.name.size(); }).name.size();
        std::println("Usage: {} [-j|--json] [-h|--help] <command>", prog);
        std::println("");
        std::println("Commands:");
        for (const auto& spec : commands) {
            std::println("  {}{}{}", spec.name, std::string((width - spec.name.size()) + 2, ' '), spec.description);
        }
    }

}

int main(int argc, char* argv[]) {
    bool json_output = false;
    std::optional<std::string_view> cmd;
    const std::string_view prog = (argc > 0 && argv[0]) ? argv[0] : "frostctl";

    const std::span raw_args(argv + 1, static_cast<size_t>(argc > 1 ? argc - 1 : 0));
    for (const char* raw : raw_args) {
        const std::string_view arg = raw;
        if (arg == "-j" || arg == "--json") {
            json_output = true;
        } else if (arg == "-h" || arg == "--help") {
            print_usage(prog);
            return 0;
        } else if (arg.starts_with('-')) {
            std::println(stderr, "frostctl: unknown option '{}'", arg);
            print_usage(prog);
            return 1;
        } else if (!cmd) {
            cmd = arg;
        } else {
            std::println(stderr, "frostctl: unexpected argument '{}'", arg);
            print_usage(prog);
            return 1;
        }
    }

    if (!cmd) {
        print_usage(prog);
        return 1;
    }

    const auto spec_it = std::ranges::find(commands, *cmd, &CommandSpec::name);
    if (spec_it == commands.end()) {
        std::println(stderr, "frostctl: unknown command '{}'", *cmd);
        print_usage(prog);
        return 1;
    }

    std::string error;
    UniqueFd sock = resolve_and_connect(error);
    if (!sock.valid()) {
        std::println(stderr, "frostctl: {}", error);
        return 1;
    }

    std::string payload = make_request(spec_it->name);
    payload.push_back('\n');

    if (!write_all(sock.get(), payload, error)) {
        std::println(stderr, "frostctl: write failed: {}", error);
        return 1;
    }

    if (spec_it->blocking_wait) {
        constexpr timeval no_timeout{.tv_sec = 0, .tv_usec = 0};
        setsockopt(sock.get(), SOL_SOCKET, SO_RCVTIMEO, &no_timeout, sizeof(no_timeout));
    }

    const auto line = read_line(sock.get(), error);
    if (!line) {
        std::println(stderr, "frostctl: read failed: {}", error);
        return 1;
    }

    json response;
    try {
        response = json::parse(*line);
    } catch (const std::exception& e) {
        std::println(stderr, "frostctl: invalid JSON response: {}", e.what());
        return 1;
    }

    if (!response.is_object() || !response.contains(key_ok) || !response[key_ok].is_boolean()) {
        std::println(stderr, "frostctl: invalid IPC response");
        return 1;
    }

    if (!response[key_ok].get<bool>()) {
        std::println(stderr, "frostctl: {}", get_string(response, key_error, "unknown error"));
        return 1;
    }

    if (json_output) {
        if (response.contains(key_data)) {
            std::println("{}", dump_json(response[key_data]));
        } else {
            std::println("{}", dump_json(response));
        }
    } else if (!response.contains(key_data) || !spec_it->format(response[key_data])) {
        std::println(stderr, "frostctl: invalid {} response", spec_it->name);
        return 1;
    }

    return 0;
}
