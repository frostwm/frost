#include "frost/config.hpp"
#include "frost/config/parser.hpp"
#include "frost/log.hpp"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <sys/inotify.h>
#include <unistd.h>
#include <utility>
#include <vector>

namespace frost {

    namespace {

        constexpr char default_config_raw[] = {
#embed "../../resources/default-config.kdl"
        };
        constexpr std::string_view default_config_kdl{default_config_raw, sizeof(default_config_raw)};

        std::string output_description(const wlr_output* output) {
            std::string desc;
            for (const char* part : {output->make, output->model, output->serial}) {
                if (part && *part != '\0') {
                    if (!desc.empty()) {
                        desc.push_back(' ');
                    }
                    desc.append(part);
                }
            }
            return desc;
        }

        void log_config_error(const ConfigError& err) {
            if (err.loc) {
                log_error("{} [{}:{}]", err.message, err.loc->line, err.loc->column);
            } else {
                log_error("{}", err.message);
            }
        }

    }

    Config::Config(wl_event_loop* event_loop, std::optional<std::filesystem::path> custom_path, uint32_t mod_key)
        : m_path(resolve_path(custom_path)), m_mod_key(mod_key) {
        std::error_code ec;
        std::vector<ConfigError> gen_errors;
        const bool has_file =
            custom_path.has_value() || std::filesystem::exists(m_path, ec) || generate_default_config(gen_errors);
        if (!has_file) {
            m_errors = std::move(gen_errors);
        }
        if (!has_file || !reload()) {
            log_error("falling back to built-in default config");
            load_from_string(default_config_kdl, "built-in defaults", /*record_errors=*/false);
        }
        setup_watcher(event_loop);
    }

    Config::~Config() {
        if (m_inotify_source) {
            wl_event_source_remove(m_inotify_source);
        }
        if (m_inotify_fd >= 0) {
            close(m_inotify_fd);
        }
    }

    std::filesystem::path Config::resolve_path(const std::optional<std::filesystem::path>& custom_path) {
        std::filesystem::path path;
        if (custom_path.has_value()) {
            path = *custom_path;
        } else if (const char* xdg_config = std::getenv("XDG_CONFIG_HOME"); xdg_config && *xdg_config != '\0') {
            path = std::filesystem::path(xdg_config) / "frost" / "config.kdl";
        } else if (const char* home = std::getenv("HOME"); home && *home != '\0') {
            path = std::filesystem::path(home) / ".config" / "frost" / "config.kdl";
        }

        if (!path.empty()) {
            path = std::filesystem::absolute(path);
        }
        return path;
    }

    bool Config::generate_default_config(std::vector<ConfigError>& errors) {
        if (m_path.empty()) {
            return false;
        }

        auto record = [&errors](std::string msg) {
            ConfigError err{.loc = std::nullopt, .message = std::move(msg)};
            log_config_error(err);
            errors.push_back(std::move(err));
        };

        if (const auto parent_dir = m_path.parent_path(); !parent_dir.empty()) {
            std::error_code ec;
            std::filesystem::create_directories(parent_dir, ec);
            if (ec) {
                record(std::format("failed to create config directory: {}", ec.message()));
                return false;
            }
        }

        std::ofstream file(m_path, std::ios::binary);
        if (!file.is_open()) {
            record("failed to write default config");
            return false;
        }

        file.write(default_config_kdl.data(), static_cast<std::streamsize>(default_config_kdl.size()));
        if (file.fail()) {
            record("failed to write default config");
            return false;
        }

        log_info("generated default config at '{}'", m_path.c_str());
        return true;
    }

    void Config::update_watches() {
        if (m_inotify_fd < 0 || m_path.empty()) {
            return;
        }

        for (int wd : m_watch_descriptors) {
            inotify_rm_watch(m_inotify_fd, wd);
        }
        m_watch_descriptors.clear();

        auto add_watch = [this](const std::filesystem::path& p, uint32_t mask) {
            if (const int wd = inotify_add_watch(m_inotify_fd, p.c_str(), mask); wd >= 0) {
                m_watch_descriptors.push_back(wd);
                return true;
            }
            return false;
        };

        constexpr uint32_t watch_mask = IN_CLOSE_WRITE | IN_MOVED_TO | IN_CREATE;
        const auto parent_dir = m_path.parent_path();
        if (!parent_dir.empty() && !add_watch(parent_dir, watch_mask)) {
            if (const auto grandparent = parent_dir.parent_path(); !grandparent.empty()) {
                add_watch(grandparent, watch_mask);
            }
        }

        m_real_filename.clear();
        std::error_code ec;
        const auto real_path = std::filesystem::canonical(m_path, ec);
        if (!ec && real_path != m_path) {
            if (real_path.filename() != m_path.filename()) {
                m_real_filename = real_path.filename();
            }
            if (real_path.has_parent_path() && real_path.parent_path() != parent_dir) {
                add_watch(real_path.parent_path(), IN_CLOSE_WRITE | IN_MOVED_TO);
            }
        }
    }

    void Config::setup_watcher(wl_event_loop* event_loop) {
        if (!event_loop || m_path.empty()) {
            return;
        }

        m_inotify_fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
        if (m_inotify_fd < 0) {
            return;
        }

        update_watches();

        auto on_inotify = [](int fd, uint32_t, void* data) {
            auto* self = static_cast<Config*>(data);
            const auto target_filename = self->m_path.filename();
            const auto parent_dirname = self->m_path.parent_path().filename();
            alignas(inotify_event) std::array<char, 4096> buf{};
            bool should_reload = false;
            bool dir_created = false;

            while (true) {
                const ssize_t len = read(fd, buf.data(), buf.size());
                if (len <= 0) {
                    break;
                }
                for (ssize_t i = 0; i + static_cast<ssize_t>(sizeof(inotify_event)) <= len;) {
                    const auto* ev = reinterpret_cast<const inotify_event*>(&buf[static_cast<size_t>(i)]);
                    if (ev->len > 0) {
                        const bool is_write_or_move = (ev->mask & (IN_CLOSE_WRITE | IN_MOVED_TO)) != 0;
                        if (target_filename == ev->name ||
                            (!self->m_real_filename.empty() && self->m_real_filename == ev->name)) {
                            std::error_code ec;
                            if (is_write_or_move || std::filesystem::is_symlink(self->m_path, ec)) {
                                should_reload = true;
                            }
                        } else if ((ev->mask & IN_ISDIR) && parent_dirname == ev->name) {
                            dir_created = true;
                        }
                    }
                    i += static_cast<ssize_t>(sizeof(inotify_event)) + ev->len;
                }
            }

            std::error_code ec;
            if (should_reload || (dir_created && std::filesystem::exists(self->m_path, ec))) {
                self->reload();
            } else if (dir_created) {
                self->update_watches();
            }
            return 0;
        };

        m_inotify_source = wl_event_loop_add_fd(event_loop, m_inotify_fd, WL_EVENT_READABLE, on_inotify, this);
    }

    bool Config::fail_load(ConfigError err, bool record_errors) {
        log_config_error(err);
        if (record_errors) {
            m_errors.clear();
            m_errors.push_back(std::move(err));
            if (m_on_error) {
                m_on_error();
            }
        }
        return false;
    }

    bool Config::load_from_string(std::string_view content, const char* source_name, bool record_errors) {
        auto parsed = config::parse(content, m_mod_key);
        if (!parsed) {
            return fail_load(std::move(parsed.error()), record_errors);
        }

        for (const auto& err : parsed->errors) {
            log_config_error(err);
        }

        m_data = std::move(parsed->data);
        if (record_errors) {
            m_errors = std::move(parsed->errors);
        }
        log_info("loaded config from '{}'", source_name);

        if (m_on_reload) {
            m_on_reload();
        }
        return true;
    }

    bool Config::reload() {
        update_watches();

        std::error_code ec;
        if (m_path.empty() || !std::filesystem::exists(m_path, ec)) {
            return fail_load(ConfigError{.loc = std::nullopt, .message = "config file does not exist"}, true);
        }
        if (std::filesystem::is_directory(m_path, ec)) {
            return fail_load(ConfigError{.loc = std::nullopt, .message = "config path is a directory"}, true);
        }

        std::ifstream file(m_path, std::ios::binary);
        if (!file.is_open()) {
            return fail_load(ConfigError{.loc = std::nullopt, .message = "failed to open config file"}, true);
        }

        std::string content;
        std::array<char, 4096> buf{};
        while (file.read(buf.data(), static_cast<std::streamsize>(buf.size())) || file.gcount() > 0) {
            content.append(buf.data(), static_cast<size_t>(file.gcount()));
        }
        if (file.bad()) {
            return fail_load(ConfigError{.loc = std::nullopt, .message = "failed to read config file"}, true);
        }
        return load_from_string(content, m_path.c_str());
    }

    const LayoutConfig& Config::layout(uint32_t workspace_id) const noexcept {
        auto it = std::ranges::find_if(m_data.workspaces,
                                       [workspace_id](const WorkspaceConfig& ws) { return ws.id == workspace_id; });
        return it != m_data.workspaces.end() ? it->layout : m_data.layout;
    }

    const OutputConfig* Config::output_config(const wlr_output* output) const noexcept {
        if (!output) {
            return nullptr;
        }
        if (output->name && *output->name != '\0') {
            auto it =
                std::ranges::find_if(m_data.outputs, [name = std::string_view(output->name)](const OutputConfig& cfg) {
                    return config::iequals(cfg.name, name);
                });
            if (it != m_data.outputs.end()) {
                return &*it;
            }
        }
        if (const std::string desc = output_description(output); !desc.empty()) {
            auto it = std::ranges::find_if(
                m_data.outputs, [&desc](const OutputConfig& cfg) { return config::iequals(cfg.name, desc); });
            if (it != m_data.outputs.end()) {
                return &*it;
            }
        }
        return nullptr;
    }

}
