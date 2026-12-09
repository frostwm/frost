#pragma once

#include "frost/animation.hpp"
#include "frost/ui/render.hpp"
#include "frost/wlroots.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>
#include <utility>

namespace frost {
    class Compositor;
}

namespace frost::ui {

    [[nodiscard]] inline std::pair<int, int> fit_extent(int width, int height, int max_width, int max_height) noexcept {
        const int safe_w = std::max(1, width);
        const int safe_h = std::max(1, height);
        if (max_width <= 0 || max_height <= 0 || (safe_w <= max_width && safe_h <= max_height)) {
            return {safe_w, safe_h};
        }
        const double fit = std::min(static_cast<double>(max_width) / safe_w, static_cast<double>(max_height) / safe_h);
        return {
            std::max(1, static_cast<int>(std::floor(safe_w * fit))),
            std::max(1, static_cast<int>(std::floor(safe_h * fit))),
        };
    }

    class AnimatedOverlay {
    public:
        virtual ~AnimatedOverlay();

        AnimatedOverlay(const AnimatedOverlay&) = delete;
        AnimatedOverlay& operator=(const AnimatedOverlay&) = delete;

        [[nodiscard]] bool is_open() const noexcept { return m_state == State::Showing || m_state == State::Visible; }
        [[nodiscard]] bool is_visible() const noexcept { return m_state != State::Hidden; }

        bool step(TimePoint now) noexcept;
        void snap();
        virtual bool sync();

    protected:
        AnimatedOverlay(Compositor& compositor, SpringConfig spring_config);

        enum class State : uint8_t {
            Hidden,
            Showing,
            Visible,
            Hiding,
        };

        [[nodiscard]] State state() const noexcept { return m_state; }
        [[nodiscard]] double spring_value() const noexcept { return m_spring.value(); }

        void begin_show(double start = 0.0);
        bool begin_hide(bool immediate = false);
        void reset_hidden() noexcept;
        void clear_cache() noexcept { m_cache.clear(); }

        [[nodiscard]] bool rebuild_scene();
        [[nodiscard]] virtual std::optional<TextBoxStyle> current_style() const noexcept = 0;
        [[nodiscard]] virtual bool add_output_node(const wlr_box& box, const Buffer& buffer) = 0;
        virtual void clear_nodes() noexcept = 0;
        virtual void apply_visuals() noexcept = 0;
        virtual void on_shown() noexcept {}
        virtual void on_hidden() noexcept {}

        Compositor& m_compositor;
        scene::Tree* m_tree = nullptr;

    private:
        [[nodiscard]] bool is_animating() const noexcept {
            return m_state == State::Showing || m_state == State::Hiding;
        }
        void finish_hide() noexcept;
        void clear_scene() noexcept;
        void schedule_frames() const noexcept;

        State m_state = State::Hidden;
        Spring m_spring;
        TimePoint m_last_time{};
        ScaleCache m_cache;
    };

}
