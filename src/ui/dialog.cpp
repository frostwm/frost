#include "frost/ui/dialog.hpp"
#include "frost/compositor.hpp"
#include "frost/config.hpp"
#include "frost/output.hpp"
#include "frost/scene.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace frost::ui {

    namespace {

        constexpr TextBoxStyle exit_dialog_style{
            .markup = "Are you sure you want to exit frost?\n\n"
                      "Press <span face='mono' bgcolor='#2C2C2C'> Enter </span> to confirm.",
            .font = "sans 14px",
            .padding = 16,
            .border_width = 8,
            .bg_color = {0.1, 0.1, 0.1},
            .fg_color = {1.0, 1.0, 1.0},
            .border_color = {1.0, 0.3, 0.3},
            .center_align = true,
        };
        constexpr float backdrop_alpha = 0.4f;

    }

    ExitDialog::ExitDialog(Compositor& compositor)
        : m_compositor(compositor), m_tree(wlr_scene_tree_create(m_compositor.scene().ui())) {
        if (m_tree) {
            wlr_scene_node_set_enabled(&m_tree->node, false);
        }
    }

    ExitDialog::~ExitDialog() {
        clear_scene();
        if (m_tree) {
            wlr_scene_node_destroy(&m_tree->node);
            m_tree = nullptr;
        }
        m_cache.clear();
    }

    bool ExitDialog::show() {
        if (is_open()) {
            return true;
        }

        const double start = (m_state == State::Hiding) ? m_spring.value() : 0.0;
        rebuild_scene();
        if (m_output_nodes.empty()) {
            m_state = State::Hidden;
            m_spring.reset(0.0, 0.0);
            return false;
        }

        if (m_compositor.config().animations().enabled) {
            m_state = State::Showing;
            m_spring.reset(start, 0.0);
            m_spring.set_target(1.0);
            m_last_time = Clock::now();
        } else {
            m_state = State::Visible;
            m_spring.reset(1.0, 0.0);
        }

        apply_visuals();
        schedule_frames();
        return true;
    }

    bool ExitDialog::hide(bool immediate) {
        if (!is_open() && !(immediate && is_visible())) {
            return false;
        }

        if (immediate || !m_compositor.config().animations().enabled) {
            m_state = State::Hidden;
            m_spring.reset(0.0, 0.0);
            clear_scene();
            schedule_frames();
            return true;
        }

        const double start = m_spring.value();
        m_state = State::Hiding;
        m_spring.reset(start, 0.0);
        m_spring.set_target(0.0);
        m_last_time = Clock::now();
        apply_visuals();
        schedule_frames();
        return true;
    }

    bool ExitDialog::sync() {
        if (!is_visible()) {
            return false;
        }

        const bool was_open = is_open();
        rebuild_scene();
        if (m_output_nodes.empty()) {
            m_state = State::Hidden;
            m_spring.reset(0.0, 0.0);
            return was_open;
        }

        apply_visuals();
        schedule_frames();
        return false;
    }

    bool ExitDialog::step(TimePoint now) noexcept {
        if (!is_animating()) {
            return false;
        }

        const double dt = step_dt(m_last_time, now, 0.05, m_compositor.config().animations().slowdown);
        m_last_time = now;
        m_spring.advance(dt);

        if (m_state == State::Showing && m_spring.is_settled()) {
            m_state = State::Visible;
            m_spring.reset(1.0, 0.0);
        } else if (m_state == State::Hiding && (m_spring.value() <= 0.005 || m_spring.is_settled())) {
            m_state = State::Hidden;
            m_spring.reset(0.0, 0.0);
            clear_scene();
            return false;
        }

        apply_visuals();
        return is_animating();
    }

    void ExitDialog::snap() {
        if (m_state == State::Showing) {
            m_state = State::Visible;
            m_spring.reset(1.0, 0.0);
            apply_visuals();
            schedule_frames();
        } else if (m_state == State::Hiding) {
            m_state = State::Hidden;
            m_spring.reset(0.0, 0.0);
            clear_scene();
            schedule_frames();
        }
    }

    void ExitDialog::clear_scene() noexcept {
        m_output_nodes.clear();
        if (!m_tree) {
            return;
        }
        wlr_scene_node_set_enabled(&m_tree->node, false);
        wlr_scene_node* child = nullptr;
        wlr_scene_node* next = nullptr;
        wl_list_for_each_safe(child, next, &m_tree->children, link) {
            wlr_scene_node_destroy(child);
        }
    }

    void ExitDialog::rebuild_scene() {
        clear_scene();
        if (!m_tree) {
            return;
        }

        for (const auto& out : m_compositor.outputs()) {
            if (!out->is_enabled()) {
                continue;
            }
            const wlr_box box = out->layout_box();
            if (box.width <= 0 || box.height <= 0) {
                continue;
            }

            const Buffer* buf = m_cache.get_or_fallback(out->raw()->scale, exit_dialog_style);
            if (!buf) {
                continue;
            }

            static constexpr std::array<float, 4> init_color{0.0f, 0.0f, 0.0f, 0.0f};
            wlr_scene_rect* backdrop = wlr_scene_rect_create(m_tree, box.width, box.height, init_color.data());
            if (!backdrop) {
                continue;
            }
            wlr_scene_node_set_position(&backdrop->node, box.x, box.y);

            wlr_scene_buffer* dialog = wlr_scene_buffer_create(m_tree, buf->raw());
            if (!dialog) {
                wlr_scene_node_destroy(&backdrop->node);
                continue;
            }

            m_output_nodes.push_back(OutputNode{
                .backdrop = backdrop,
                .dialog = dialog,
                .logical_width = buf->logical_width(),
                .logical_height = buf->logical_height(),
                .box = box,
            });
        }

        wlr_scene_node_set_enabled(&m_tree->node, !m_output_nodes.empty());
    }

    void ExitDialog::apply_visuals() noexcept {
        const double val = m_spring.value();
        const float opacity = static_cast<float>(std::clamp(val, 0.0, 1.0));
        const double anim_scale = 0.8 + (0.2 * std::max(0.0, val));
        const std::array<float, 4> backdrop_color{0.0f, 0.0f, 0.0f, backdrop_alpha * opacity};

        for (const auto& node : m_output_nodes) {
            wlr_scene_rect_set_color(node.backdrop, backdrop_color.data());

            int dst_w = scaled_extent(node.logical_width, anim_scale);
            int dst_h = scaled_extent(node.logical_height, anim_scale);
            if (dst_w > node.box.width || dst_h > node.box.height) {
                const double fit =
                    std::min(static_cast<double>(node.box.width) / dst_w, static_cast<double>(node.box.height) / dst_h);
                dst_w = std::max(1, static_cast<int>(std::floor(dst_w * fit)));
                dst_h = std::max(1, static_cast<int>(std::floor(dst_h * fit)));
            }
            const int x = node.box.x + center_offset(node.box.width, dst_w);
            const int y = node.box.y + center_offset(node.box.height, dst_h);

            wlr_scene_node_set_position(&node.dialog->node, x, y);
            wlr_scene_buffer_set_dest_size(node.dialog, dst_w, dst_h);
            wlr_scene_buffer_set_opacity(node.dialog, opacity);
        }
    }

    void ExitDialog::schedule_frames() const noexcept {
        for (const auto& out : m_compositor.outputs()) {
            if (out->is_enabled() && out->raw()) {
                wlr_output_schedule_frame(out->raw());
            }
        }
    }

}
