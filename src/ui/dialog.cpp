#include "frost/ui/dialog.hpp"

#include <algorithm>
#include <array>

namespace frost::ui {

    namespace {

        constexpr SpringConfig exit_dialog_spring{
            .stiffness = 500.0,
            .damping_ratio = 0.6,
            .pos_epsilon = 0.01,
            .vel_epsilon = 0.05,
        };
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

    ExitDialog::ExitDialog(Compositor& compositor) : AnimatedOverlay(compositor, exit_dialog_spring) {}

    bool ExitDialog::show() {
        if (is_open()) {
            return true;
        }

        const double start = (state() == State::Hiding) ? spring_value() : 0.0;
        if (!rebuild_scene()) {
            reset_hidden();
            return false;
        }

        begin_show(start);
        return true;
    }

    bool ExitDialog::hide(bool immediate) {
        return begin_hide(immediate);
    }

    std::optional<TextBoxStyle> ExitDialog::current_style() const noexcept {
        return exit_dialog_style;
    }

    bool ExitDialog::add_output_node(const wlr_box& box, const Buffer& buffer) {
        static constexpr std::array<float, 4> init_color{0.0f, 0.0f, 0.0f, 0.0f};
        scene::Rect* backdrop = m_tree->create_rect(box.width, box.height, init_color);
        if (!backdrop) {
            return false;
        }
        backdrop->set_position(box.x, box.y);

        scene::Buffer* dialog = m_tree->create_buffer(buffer.raw());
        if (!dialog) {
            backdrop->destroy();
            return false;
        }

        m_output_nodes.push_back(OutputNode{
            .backdrop = backdrop,
            .dialog = dialog,
            .logical_width = buffer.logical_width(),
            .logical_height = buffer.logical_height(),
            .box = box,
        });
        return true;
    }

    void ExitDialog::apply_visuals() noexcept {
        const double val = spring_value();
        const float opacity = static_cast<float>(std::clamp(val, 0.0, 1.0));
        const double anim_scale = 0.8 + (0.2 * std::max(0.0, val));
        const std::array<float, 4> backdrop_color{0.0f, 0.0f, 0.0f, backdrop_alpha * opacity};

        for (const auto& node : m_output_nodes) {
            node.backdrop->set_color(backdrop_color);

            const auto [dst_w, dst_h] =
                fit_extent(scaled_extent(node.logical_width, anim_scale),
                           scaled_extent(node.logical_height, anim_scale), node.box.width, node.box.height);
            const int x = node.box.x + center_offset(node.box.width, dst_w);
            const int y = node.box.y + center_offset(node.box.height, dst_h);

            node.dialog->set_position(x, y);
            node.dialog->set_dest_size(dst_w, dst_h);
            node.dialog->set_opacity(opacity);
        }
    }

}
