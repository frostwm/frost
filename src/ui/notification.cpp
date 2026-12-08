#include "frost/ui/notification.hpp"
#include "frost/compositor.hpp"
#include "frost/config.hpp"
#include "frost/output.hpp"
#include "frost/scene.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <format>
#include <iterator>
#include <string_view>
#include <utility>

namespace frost::ui {

    namespace {

        constexpr size_t max_line_bytes = 120;
        constexpr int auto_hide_ms = 6000;
        constexpr int top_margin = 16;

        [[nodiscard]] TextBoxStyle make_notification_style(std::string_view markup) noexcept {
            return TextBoxStyle{
                .markup = markup,
                .font = "sans 14px",
                .padding = 10,
                .padding_x = 14,
                .border_width = 4,
                .bg_color = {0.1, 0.1, 0.1},
                .fg_color = {0.92, 0.92, 0.92},
                .border_color = {1.0, 0.3, 0.3},
                .center_align = false,
            };
        }

        void append_escaped_text(std::string& out, std::string_view text) {
            for (const char ch : text) {
                switch (ch) {
                    case '&':
                        out.append("&amp;");
                        break;
                    case '<':
                        out.append("&lt;");
                        break;
                    case '>':
                        out.append("&gt;");
                        break;
                    default:
                        out.push_back(ch);
                        break;
                }
            }
        }

        [[nodiscard]] bool is_token_before(char ch) noexcept {
            return ch == ' ' || ch == '(';
        }

        [[nodiscard]] bool is_token_after(char ch) noexcept {
            return ch == ' ' || ch == ',' || ch == ';' || ch == ')' || ch == ':';
        }

        [[nodiscard]] size_t utf8_seq_len(std::string_view s, size_t i) noexcept {
            const auto b0 = static_cast<unsigned char>(s[i]);
            if (b0 < 0x80U) {
                return 1;
            }
            auto is_cont = [s](size_t idx) noexcept {
                return idx < s.size() && (static_cast<unsigned char>(s[idx]) & 0xC0U) == 0x80U;
            };
            if (b0 >= 0xC2U && b0 <= 0xDFU && is_cont(i + 1)) {
                return 2;
            }
            if (b0 >= 0xE0U && b0 <= 0xEFU && is_cont(i + 1) && is_cont(i + 2)) {
                const auto b1 = static_cast<unsigned char>(s[i + 1]);
                if ((b0 == 0xE0U && b1 < 0xA0U) || (b0 == 0xEDU && b1 >= 0xA0U)) {
                    return 0;
                }
                return 3;
            }
            if (b0 >= 0xF0U && b0 <= 0xF4U && is_cont(i + 1) && is_cont(i + 2) && is_cont(i + 3)) {
                const auto b1 = static_cast<unsigned char>(s[i + 1]);
                if ((b0 == 0xF0U && b1 < 0x90U) || (b0 == 0xF4U && b1 >= 0x90U)) {
                    return 0;
                }
                return 4;
            }
            return 0;
        }

        void append_escaped_line(std::string& out, std::string_view raw) {
            std::string normalized;
            normalized.reserve(std::min(raw.size(), max_line_bytes + 4));
            bool prev_space = true;
            for (size_t i = 0; i < raw.size();) {
                const size_t seq = utf8_seq_len(raw, i);
                if (seq == 0) {
                    normalized.push_back('?');
                    prev_space = false;
                    ++i;
                } else if (seq == 1) {
                    const auto uch = static_cast<unsigned char>(raw[i]);
                    if (uch <= 0x20U || uch == 0x7FU) {
                        if (!prev_space) {
                            normalized.push_back(' ');
                            prev_space = true;
                        }
                    } else {
                        normalized.push_back(raw[i]);
                        prev_space = false;
                    }
                    ++i;
                } else {
                    normalized.append(raw.substr(i, seq));
                    prev_space = false;
                    i += seq;
                }
                if (normalized.size() > max_line_bytes + 1) {
                    break;
                }
            }
            if (!normalized.empty() && normalized.back() == ' ') {
                normalized.pop_back();
            }
            if (normalized.empty()) {
                out.append("unknown error");
                return;
            }

            bool truncated = false;
            std::string_view view = normalized;
            if (view.size() > max_line_bytes) {
                size_t len = max_line_bytes;
                while (len > 0 && (static_cast<unsigned char>(view[len]) & 0xC0U) == 0x80U) {
                    --len;
                }
                view = view.substr(0, len);
                while (!view.empty() && view.back() == ' ') {
                    view.remove_suffix(1);
                }
                truncated = true;
            }

            size_t pos = 0;
            while (pos < view.size()) {
                const size_t quote = view.find('\'', pos);
                if (quote == std::string_view::npos) {
                    append_escaped_text(out, view.substr(pos));
                    break;
                }
                const bool ok_before = (quote == 0 || is_token_before(view[quote - 1]));
                const size_t end = ok_before ? view.find('\'', quote + 1) : std::string_view::npos;
                const bool ok_after = (end != std::string_view::npos && end > quote + 1 &&
                                       (end + 1 == view.size() || is_token_after(view[end + 1])));
                if (!ok_after) {
                    append_escaped_text(out, view.substr(pos, quote - pos + 1));
                    pos = quote + 1;
                    continue;
                }
                append_escaped_text(out, view.substr(pos, quote - pos));
                out.append("<span face='mono' foreground='#ffffff' bgcolor='#2C2C2C'> ");
                append_escaped_text(out, view.substr(quote + 1, end - quote - 1));
                out.append(" </span>");
                pos = end + 1;
            }
            if (truncated) {
                out.append("...");
            }
        }

    }

    std::string format_config_error_markup(std::span<const ConfigError> errors) {
        if (errors.empty()) {
            return "Failed to parse the config file.";
        }

        const ConfigError& first = errors[0];
        std::string out;
        if (const auto& loc = first.loc) {
            std::format_to(std::back_inserter(out), "<span foreground='#888888'>config [{}:{}] —</span> ", loc->line,
                           loc->column);
        } else {
            out.append("<span foreground='#888888'>config —</span> ");
        }
        append_escaped_line(out, first.message);
        if (errors.size() > 1) {
            std::format_to(std::back_inserter(out), " <span foreground='#888888'>(+{} more)</span>", errors.size() - 1);
        }
        return out;
    }

    ConfigNotification::ConfigNotification(Compositor& compositor)
        : m_compositor(compositor), m_tree(m_compositor.scene().ui()->create_tree()) {
        if (m_tree) {
            m_tree->set_enabled(false);
        }
    }

    ConfigNotification::~ConfigNotification() {
        cancel_timer();
        clear_scene();
        if (m_tree) {
            m_tree->destroy();
            m_tree = nullptr;
        }
    }

    void ConfigNotification::show(std::span<const ConfigError> errors) {
        cancel_timer();

        std::string next_markup = format_config_error_markup(errors);
        if (next_markup != m_markup) {
            m_markup = std::move(next_markup);
            m_cache.clear();
        }

        m_pending = false;
        rebuild_scene();
        if (m_output_nodes.empty()) {
            m_state = State::Hidden;
            m_spring.reset(0.0, 0.0);
            m_pending = true;
            return;
        }

        begin_show();
    }

    void ConfigNotification::hide(bool immediate) {
        m_pending = false;
        cancel_timer();

        if (m_state == State::Hidden) {
            m_markup.clear();
            m_cache.clear();
            return;
        }

        if (immediate || !m_compositor.config().animations().enabled) {
            finish_hide();
            schedule_frames();
            return;
        }

        if (m_state == State::Hiding) {
            return;
        }

        const double start = m_spring.value();
        m_state = State::Hiding;
        m_spring.reset(start, 0.0);
        m_spring.set_target(0.0);
        m_last_time = Clock::now();
        apply_visuals();
        schedule_frames();
    }

    void ConfigNotification::sync() {
        if (m_pending) {
            rebuild_scene();
            if (m_output_nodes.empty()) {
                return;
            }
            m_pending = false;
            begin_show();
            return;
        }

        if (!is_visible()) {
            return;
        }

        rebuild_scene();
        if (m_output_nodes.empty()) {
            finish_hide();
            return;
        }

        apply_visuals();
        schedule_frames();
    }

    bool ConfigNotification::step(TimePoint now) noexcept {
        if (!is_animating()) {
            return false;
        }

        const double dt = step_dt(m_last_time, now, 0.05, m_compositor.config().animations().slowdown);
        m_last_time = now;
        m_spring.advance(dt);

        if (m_state == State::Showing && m_spring.is_settled()) {
            m_state = State::Visible;
            m_spring.reset(1.0, 0.0);
            arm_timer();
        } else if (m_state == State::Hiding && (m_spring.value() <= 0.005 || m_spring.is_settled())) {
            finish_hide();
            return false;
        }

        apply_visuals();
        return is_animating();
    }

    void ConfigNotification::snap() {
        if (m_state == State::Showing) {
            m_state = State::Visible;
            m_spring.reset(1.0, 0.0);
            arm_timer();
            apply_visuals();
            schedule_frames();
        } else if (m_state == State::Hiding) {
            finish_hide();
            schedule_frames();
        }
    }

    void ConfigNotification::begin_show() {
        if (m_compositor.config().animations().enabled) {
            m_state = State::Showing;
            m_spring.reset(0.0, 0.0);
            m_spring.set_target(1.0);
            m_last_time = Clock::now();
        } else {
            m_state = State::Visible;
            m_spring.reset(1.0, 0.0);
            arm_timer();
        }
        apply_visuals();
        schedule_frames();
    }

    void ConfigNotification::finish_hide() noexcept {
        cancel_timer();
        m_state = State::Hidden;
        m_spring.reset(0.0, 0.0);
        clear_scene();
        m_markup.clear();
        m_cache.clear();
    }

    void ConfigNotification::clear_scene() noexcept {
        m_output_nodes.clear();
        if (!m_tree) {
            return;
        }
        m_tree->set_enabled(false);
        m_tree->destroy_children();
    }

    void ConfigNotification::rebuild_scene() {
        clear_scene();
        if (!m_tree || m_markup.empty()) {
            return;
        }

        const TextBoxStyle style = make_notification_style(m_markup);
        for (const auto& out : m_compositor.outputs()) {
            if (!out->is_enabled()) {
                continue;
            }
            const wlr_box box = out->layout_box();
            if (box.width <= 0 || box.height <= 0) {
                continue;
            }

            const Buffer* buf = m_cache.get_or_fallback(out->raw()->scale, style);
            if (!buf) {
                continue;
            }

            scene::Tree* clip_tree = m_tree->create_tree();
            if (!clip_tree) {
                continue;
            }
            clip_tree->set_position(box.x, box.y);
            clip_tree->set_clip(wlr_box{.x = 0, .y = 0, .width = box.width, .height = box.height});

            scene::Buffer* banner = clip_tree->create_buffer(buf->raw());
            if (!banner) {
                clip_tree->destroy();
                continue;
            }

            int dst_w = buf->logical_width();
            int dst_h = buf->logical_height();
            const int max_w = std::max(1, box.width - (top_margin * 2));
            const int max_h = std::max(1, box.height - (top_margin * 2));
            if (dst_w > max_w || dst_h > max_h) {
                const double fit = std::min(static_cast<double>(max_w) / dst_w, static_cast<double>(max_h) / dst_h);
                dst_w = std::max(1, static_cast<int>(std::floor(dst_w * fit)));
                dst_h = std::max(1, static_cast<int>(std::floor(dst_h * fit)));
            }
            banner->set_dest_size(dst_w, dst_h);

            const int margin = std::min(top_margin, std::max(0, box.height - dst_h));
            m_output_nodes.push_back(OutputNode{
                .banner = banner,
                .x = center_offset(box.width, dst_w),
                .height = dst_h,
                .margin = margin,
            });
        }
    }

    void ConfigNotification::apply_visuals() noexcept {
        const double val = std::clamp(m_spring.value(), 0.0, 1.0);

        for (const auto& node : m_output_nodes) {
            const double y_range = static_cast<double>(node.height + node.margin);
            const int y = static_cast<int>(std::lround(-static_cast<double>(node.height) + (val * y_range)));
            node.banner->set_position(node.x, y);
        }

        if (m_tree) {
            m_tree->set_enabled(!m_output_nodes.empty());
        }
    }

    void ConfigNotification::schedule_frames() const noexcept {
        for (const auto& out : m_compositor.outputs()) {
            if (out->is_enabled() && out->raw()) {
                wlr_output_schedule_frame(out->raw());
            }
        }
    }

    void ConfigNotification::arm_timer() noexcept {
        cancel_timer();
        wl_display* display = m_compositor.display();
        if (!display) {
            return;
        }
        wl_event_loop* loop = wl_display_get_event_loop(display);
        if (!loop) {
            return;
        }
        m_hide_timer = wl_event_loop_add_timer(
            loop,
            [](void* data) -> int {
                auto* self = static_cast<ConfigNotification*>(data);
                self->hide();
                return 0;
            },
            this);
        if (m_hide_timer) {
            wl_event_source_timer_update(m_hide_timer, auto_hide_ms);
        }
    }

    void ConfigNotification::cancel_timer() noexcept {
        if (m_hide_timer) {
            wl_event_source_remove(m_hide_timer);
            m_hide_timer = nullptr;
        }
    }

}
