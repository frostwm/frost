#pragma once

#include "frost/animation.hpp"
#include "frost/ui/render.hpp"
#include "frost/wlroots.hpp"

#include <cstdint>
#include <vector>

namespace frost {
    class Compositor;
}

namespace frost::ui {

    class ExitDialog {
    public:
        explicit ExitDialog(Compositor& compositor);
        ~ExitDialog();

        ExitDialog(const ExitDialog&) = delete;
        ExitDialog& operator=(const ExitDialog&) = delete;

        [[nodiscard]] bool is_open() const noexcept { return m_state == State::Showing || m_state == State::Visible; }
        [[nodiscard]] bool is_visible() const noexcept { return m_state != State::Hidden; }
        [[nodiscard]] bool is_animating() const noexcept {
            return m_state == State::Showing || m_state == State::Hiding;
        }

        bool show();
        bool hide(bool immediate = false);
        bool sync();
        bool step(TimePoint now) noexcept;
        void snap();

    private:
        enum class State : uint8_t {
            Hidden,
            Showing,
            Visible,
            Hiding,
        };

        struct OutputNode {
            wlr_scene_rect* backdrop = nullptr;
            wlr_scene_buffer* dialog = nullptr;
            int logical_width = 0;
            int logical_height = 0;
            wlr_box box{};
        };

        void rebuild_scene();
        void clear_scene() noexcept;
        void apply_visuals() noexcept;
        void schedule_frames() const noexcept;

        Compositor& m_compositor;
        wlr_scene_tree* m_tree = nullptr;
        State m_state = State::Hidden;
        Spring m_spring{0.0, {.stiffness = 500.0, .damping_ratio = 0.6, .pos_epsilon = 0.01, .vel_epsilon = 0.05}};
        TimePoint m_last_time{};
        ScaleCache m_cache;
        std::vector<OutputNode> m_output_nodes;
    };

}
