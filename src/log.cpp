#include "frost/log.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <format>
#include <print>
#include <string>
#include <string_view>
#include <unistd.h>

namespace frost {

    namespace {
        using namespace std::chrono;

        wlr_log_importance s_verbosity = WLR_INFO;
        bool s_use_color = false;
        const time_zone* s_tz = nullptr;

        struct LevelStyle {
            std::string_view name;
            std::string_view color;
        };

        constexpr auto level_styles = std::to_array<LevelStyle>({
            {.name = "SILENT", .color = ""},
            {.name = "ERROR", .color = "\033[31m"},
            {.name = " INFO", .color = "\033[32m"},
            {.name = "DEBUG", .color = "\033[34m"},
        });

        std::string_view determine_target(std::string_view file_path, char (&out)[32]) {
            if (const auto slash_pos = file_path.rfind('/'); slash_pos != std::string_view::npos) {
                file_path = file_path.substr(slash_pos + 1);
            }
            const auto stem = file_path.substr(0, file_path.find('.'));
            if (stem == "main" || stem.empty()) {
                return "frost";
            }
            const auto res = std::format_to_n(out, sizeof(out), "frost::{}", stem);
            return std::string_view(out, res.out);
        }

        void emit_formatted_line(wlr_log_importance importance, std::string_view target, std::string_view msg) {
            while (msg.ends_with('\n') || msg.ends_with('\r')) {
                msg.remove_suffix(1);
            }

            const auto now = system_clock::now();
            const auto local_now =
                s_tz ? s_tz->to_local(now) : local_time<system_clock::duration>(now.time_since_epoch());
            const auto time = floor<microseconds>(local_now);

            const auto idx = static_cast<size_t>(importance);
            const auto& style = idx < level_styles.size() ? level_styles[idx] : level_styles[2];

            if (s_use_color) {
                std::println(stderr, "\033[2m{:%T}\033[0m {}{}\033[0m \033[2m{}:\033[0m {}", time, style.color,
                             style.name, target, msg);
            } else {
                std::println(stderr, "{:%T} {} {}: {}", time, style.name, target, msg);
            }
        }

        void log_callback(wlr_log_importance importance, const char* fmt, va_list args) {
            char buffer[2048];
            const int len = std::vsnprintf(buffer, sizeof(buffer), fmt, args);
            if (len <= 0) {
                return;
            }

            const size_t actual_len = std::min(static_cast<size_t>(len), sizeof(buffer) - 1);
            std::string_view msg(buffer, actual_len);

            if (msg.starts_with('[')) {
                if (const auto close_bracket = msg.find("] "); close_bracket != std::string_view::npos) {
                    msg = msg.substr(close_bracket + 2);
                }
            }

            emit_formatted_line(importance, "wlroots", msg);
        }
    }

    namespace detail {

        bool log_enabled(wlr_log_importance importance) noexcept {
            return importance <= s_verbosity;
        }

        void log_emit(wlr_log_importance importance, std::source_location loc, std::string_view fmt,
                      std::format_args args) {
            char target_buf[32];
            const std::string_view target = determine_target(loc.file_name(), target_buf);
            const std::string formatted = std::vformat(fmt, args);
            emit_formatted_line(importance, target, formatted);
        }

    }

    void log_init(wlr_log_importance importance) {
        s_verbosity = importance;
        const char* no_color = std::getenv("NO_COLOR");
        s_use_color = isatty(STDERR_FILENO) != 0 && (no_color == nullptr || no_color[0] == '\0');
        try {
            s_tz = current_zone();
        } catch (...) {
            s_tz = nullptr;
        }
        const wlr_log_importance wlr_verbosity = (importance == WLR_SILENT)  ? WLR_SILENT
                                                 : (importance >= WLR_DEBUG) ? WLR_DEBUG
                                                                             : WLR_ERROR;
        wlr_log_init(wlr_verbosity, log_callback);
    }

}
