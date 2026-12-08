#pragma once

#include "frost/animation.hpp"
#include "frost/ui/render.hpp"
#include "frost/wlroots.hpp"

#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace frost {
    class Compositor;
    struct ConfigError;
}

namespace frost::ui {

    [[nodiscard]] std::string format_config_error_markup(std::span<const ConfigError> errors);

    class ConfigNotification {
    public:
        explicit ConfigNotification(Compositor& compositor);
        ~ConfigNotification();

        ConfigNotification(const ConfigNotification&) = delete;
        ConfigNotification& operator=(const ConfigNotification&) = delete;

        [[nodiscard]] bool is_visible() const noexcept { return m_state != State::Hidden; }

        void show(std::span<const ConfigError> errors);
        void hide(bool immediate = false);
        void sync();
        bool step(TimePoint now) noexcept;
        void snap();

    private:
        [[nodiscard]] bool is_animating() const noexcept {
            return m_state == State::Showing || m_state == State::Hiding;
        }

        enum class State : uint8_t {
            Hidden,
            Showing,
            Visible,
            Hiding,
        };

        struct OutputNode {
            scene::Buffer* banner = nullptr;
            int x = 0;
            int height = 0;
            int margin = 0;
        };

        void begin_show();
        void finish_hide() noexcept;
        void rebuild_scene();
        void clear_scene() noexcept;
        void apply_visuals() noexcept;
        void schedule_frames() const noexcept;
        void arm_timer() noexcept;
        void cancel_timer() noexcept;

        Compositor& m_compositor;
        scene::Tree* m_tree = nullptr;
        wl_event_source* m_hide_timer = nullptr;
        State m_state = State::Hidden;
        bool m_pending = false;
        Spring m_spring{0.0, {.stiffness = 500.0, .damping_ratio = 1.0, .pos_epsilon = 0.005, .vel_epsilon = 0.05}};
        TimePoint m_last_time{};
        std::string m_markup;
        ScaleCache m_cache;
        std::vector<OutputNode> m_output_nodes;
    };

}
