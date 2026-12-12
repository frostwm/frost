#include "frost/ui/overlay.hpp"
#include "frost/compositor.hpp"
#include "frost/config.hpp"
#include "frost/output.hpp"
#include "frost/scene.hpp"

namespace frost::ui {

    AnimatedOverlay::AnimatedOverlay(Compositor& compositor, SpringConfig spring_config)
        : m_compositor(compositor), m_tree(m_compositor.scene().ui()->create_tree()), m_spring(0.0, spring_config) {
        if (m_tree) {
            m_tree->set_enabled(false);
        }
    }

    AnimatedOverlay::~AnimatedOverlay() {
        if (m_tree) {
            m_tree->set_enabled(false);
            m_tree->destroy();
        }
    }

    bool AnimatedOverlay::sync() {
        if (!is_visible()) {
            return false;
        }

        const bool was_open = is_open();
        if (!rebuild_scene()) {
            finish_hide();
            return was_open;
        }

        apply_visuals();
        schedule_frames();
        return false;
    }

    bool AnimatedOverlay::step(TimePoint now) noexcept {
        if (!is_animating()) {
            return false;
        }

        const double dt = step_dt(m_last_time, now, 0.05, m_compositor.config().animations().slowdown);
        m_last_time = now;
        m_spring.advance(dt);

        if (m_state == State::Showing && m_spring.is_settled()) {
            m_state = State::Visible;
            m_spring.reset(1.0, 0.0);
            on_shown();
        } else if (m_state == State::Hiding && (m_spring.value() <= 0.005 || m_spring.is_settled())) {
            finish_hide();
            return false;
        }

        apply_visuals();
        return is_animating();
    }

    void AnimatedOverlay::snap() {
        if (m_state == State::Showing) {
            m_state = State::Visible;
            m_spring.reset(1.0, 0.0);
            on_shown();
            apply_visuals();
            schedule_frames();
        } else if (m_state == State::Hiding) {
            finish_hide();
            schedule_frames();
        }
    }

    void AnimatedOverlay::begin_show(double start) {
        if (m_compositor.config().animations().enabled) {
            m_state = State::Showing;
            m_spring.reset(start, 0.0);
            m_spring.set_target(1.0);
            m_last_time = Clock::now();
        } else {
            m_state = State::Visible;
            m_spring.reset(1.0, 0.0);
            on_shown();
        }
        apply_visuals();
        schedule_frames();
    }

    bool AnimatedOverlay::begin_hide(bool immediate) {
        if (!is_open() && !(immediate && is_visible())) {
            return false;
        }

        if (immediate || !m_compositor.config().animations().enabled) {
            finish_hide();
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

    void AnimatedOverlay::reset_hidden() noexcept {
        m_state = State::Hidden;
        m_spring.reset(0.0, 0.0);
    }

    void AnimatedOverlay::finish_hide() noexcept {
        reset_hidden();
        clear_scene();
        on_hidden();
    }

    void AnimatedOverlay::clear_scene() noexcept {
        clear_nodes();
        if (!m_tree) {
            return;
        }
        m_tree->set_enabled(false);
        m_tree->destroy_children();
    }

    bool AnimatedOverlay::rebuild_scene() {
        clear_scene();
        if (!m_tree) {
            return false;
        }

        auto style = current_style();
        if (!style) {
            return false;
        }
        const auto& rounding = m_compositor.config().decoration().rounding;
        style->corner_radius = std::max(0, rounding.radius);
        style->corner_power = rounding.power;

        bool has_nodes = false;
        for (const auto& out : m_compositor.outputs()) {
            if (!out->is_enabled() || !out->raw()) {
                continue;
            }
            const wlr_box box = out->layout_box();
            if (box.width <= 0 || box.height <= 0) {
                continue;
            }
            const Buffer* buf = m_cache.get_or_fallback(out->raw()->scale, *style);
            if (!buf) {
                continue;
            }
            if (add_output_node(box, *buf)) {
                has_nodes = true;
            }
        }

        m_tree->set_enabled(has_nodes);
        return has_nodes;
    }

    void AnimatedOverlay::schedule_frames() const noexcept {
        for (const auto& out : m_compositor.outputs()) {
            if (out->is_enabled() && out->raw()) {
                wlr_output_schedule_frame(out->raw());
            }
        }
    }

}
