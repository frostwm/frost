#include "frost/animation.hpp"
#include "frost/compositor.hpp"
#include "frost/config.hpp"
#include "frost/output.hpp"
#include "frost/window.hpp"
#include "frost/workspace.hpp"

#include <algorithm>
#include <cmath>

namespace frost {

    void Spring::advance(double dt) noexcept {
        if (dt <= 0.0) {
            return;
        }
        if (is_settled()) {
            m_value = m_target;
            m_velocity = 0.0;
            return;
        }

        const double w0 = std::sqrt(m_config.stiffness);
        const double z = m_config.damping_ratio;
        const double x0 = m_value - m_target;
        const double v0 = m_velocity;

        if (std::abs(z - 1.0) < 1e-4) {
            const double c1 = x0;
            const double c2 = v0 + (w0 * x0);
            const double decay = std::exp(-w0 * dt);
            m_value = m_target + ((c1 + (c2 * dt)) * decay);
            m_velocity = (c2 - (w0 * (c1 + (c2 * dt)))) * decay;
        } else if (z < 1.0) {
            const double wd = w0 * std::sqrt(1.0 - (z * z));
            const double gamma = z * w0;
            const double decay = std::exp(-gamma * dt);
            const double a = x0;
            const double b = (v0 + (gamma * x0)) / wd;
            const double cos_wdt = std::cos(wd * dt);
            const double sin_wdt = std::sin(wd * dt);
            m_value = m_target + (decay * ((a * cos_wdt) + (b * sin_wdt)));
            m_velocity = decay * ((((b * wd) - (a * gamma)) * cos_wdt) - (((a * wd) + (b * gamma)) * sin_wdt));
        } else {
            const double wd = w0 * std::sqrt((z * z) - 1.0);
            const double gamma = z * w0;
            const double l1 = -gamma + wd;
            const double l2 = -gamma - wd;
            const double c2 = (v0 - (l1 * x0)) / (l2 - l1);
            const double c1 = x0 - c2;
            const double e1 = std::exp(l1 * dt);
            const double e2 = std::exp(l2 * dt);
            m_value = m_target + (c1 * e1) + (c2 * e2);
            m_velocity = (c1 * l1 * e1) + (c2 * l2 * e2);
        }

        if (is_settled()) {
            m_value = m_target;
            m_velocity = 0.0;
        }
    }

    void WorkspaceAnimation::apply_positions(Workspace* current, Workspace* secondary, int secondary_offset,
                                             int current_x) noexcept {
        if (current) {
            current->tree()->set_position(current_x, 0);
            current->tree()->set_enabled(true);
        }
        if (secondary && secondary != current) {
            secondary->tree()->set_position(current_x + secondary_offset, 0);
            secondary->tree()->set_enabled(true);
        }
        if (current) {
            if (current->output().compositor().outputs().size() > 1) {
                current->apply_slide_clip(current_x);
                if (secondary && secondary != current) {
                    secondary->apply_slide_clip(current_x + secondary_offset);
                }
            } else {
                current->clear_slide_clips();
                if (secondary && secondary != current) {
                    secondary->clear_slide_clips();
                }
            }
            current->output().compositor().update_popup_positions();
        }
    }

    void WorkspaceAnimation::start(Workspace& from, Workspace& to, int span) noexcept {
        if (&from == &to || span <= 0) {
            cancel();
            return;
        }

        double start_x = 0.0;
        double start_v = 0.0;
        int outgoing_offset = 0;

        if (const auto* s = std::get_if<Sliding>(&m_state); s && s->current == &from && s->outgoing == &to) {
            start_x = s->spring.value() + s->outgoing_offset;
            start_v = s->spring.velocity();
            outgoing_offset = -s->outgoing_offset;
        } else {
            auto deactivate_if_other = [&](Workspace* ws) noexcept {
                if (ws && ws != &from && ws != &to) {
                    ws->deactivate();
                }
            };
            if (const auto* s = std::get_if<Sliding>(&m_state)) {
                deactivate_if_other(s->outgoing);
                deactivate_if_other(s->current);
            } else if (const auto* sw = std::get_if<Swiping>(&m_state)) {
                deactivate_if_other(sw->target);
                deactivate_if_other(sw->current);
            }
            const int dir = (to.id() > from.id()) ? 1 : -1;
            start_x = static_cast<double>(dir * span);
            outgoing_offset = -dir * span;
        }

        Sliding next{
            .current = &to,
            .outgoing = &from,
            .outgoing_offset = outgoing_offset,
            .last_time = Clock::now(),
        };
        next.spring.reset(start_x, start_v);
        next.spring.set_target(0.0);
        m_state = next;

        from.prepare_slide();
        to.activate();

        apply_positions(&to, &from, outgoing_offset, static_cast<int>(std::round(start_x)));
    }

    void WorkspaceAnimation::begin_swipe(Output& output) noexcept {
        if (is_busy()) {
            cancel();
        }
        output.active_workspace().snap_animations();
        m_state = Swiping{.current = &output.active_workspace()};
    }

    void WorkspaceAnimation::update_swipe(Output& output, double dx, bool natural_scroll) noexcept {
        auto* sw = std::get_if<Swiping>(&m_state);
        if (!sw || !sw->current) {
            return;
        }

        constexpr double swipe_distance = 350.0;
        const double delta = (natural_scroll ? dx : -dx) / swipe_distance;
        const uint32_t cur_id = sw->current->id();
        uint32_t max_id = 9;
        for (const auto& ws : output.workspaces()) {
            max_id = std::max(max_id, ws->id());
        }
        const double min_progress = (cur_id < max_id) ? -1.0 : 0.0;
        const double max_progress = (cur_id > 1) ? 1.0 : 0.0;
        const double old_progress = sw->progress;
        sw->progress = std::clamp(sw->progress + delta, min_progress, max_progress);
        const double actual_delta = sw->progress - old_progress;

        const int span = std::max(1, output.layout_box().width);
        const int offset = static_cast<int>(std::round(sw->progress * span));

        Workspace* target = nullptr;
        if (offset < 0 && cur_id < max_id) {
            target = &output.workspace(cur_id + 1);
            sw->target_offset = span;
        } else if (offset > 0 && cur_id > 1) {
            target = &output.workspace(cur_id - 1);
            sw->target_offset = -span;
        } else {
            sw->target_offset = 0;
        }

        if (sw->target && sw->target != target) {
            sw->target->deactivate();
        }
        if (target && sw->target != target) {
            target->restack();
        }
        sw->target = target;
        apply_positions(sw->current, sw->target, sw->target_offset, offset);

        const TimePoint now = Clock::now();
        if (sw->last_time) {
            const double dt = elapsed_seconds(*sw->last_time, now);
            if (dt > 1e-4) {
                const double v_inst = std::clamp((actual_delta * span) / dt, -10000.0, 10000.0);
                sw->velocity = (0.5 * sw->velocity) + (0.5 * v_inst);
            }
        }
        sw->last_time = now;
    }

    Workspace* WorkspaceAnimation::end_swipe(Output& output) noexcept {
        const auto* sw = std::get_if<Swiping>(&m_state);
        if (!sw || !sw->current) {
            return nullptr;
        }

        if (!sw->target) {
            cancel();
            return nullptr;
        }

        const Swiping swipe = *sw;
        const TimePoint now = Clock::now();
        double velocity = swipe.velocity;
        if (swipe.last_time && elapsed_seconds(*swipe.last_time, now) > 0.08) {
            velocity = 0.0;
        }

        constexpr double commit_threshold = 0.25;
        constexpr double fling_velocity_threshold = 400.0;

        const int dir = (swipe.target->id() > swipe.current->id()) ? -1 : 1;
        const bool commit = (std::abs(velocity) > fling_velocity_threshold)
                                ? ((dir == -1 && velocity < 0.0) || (dir == 1 && velocity > 0.0))
                                : (std::abs(swipe.progress) >= commit_threshold);

        const int span = std::max(1, output.layout_box().width);
        const double cur_offset = swipe.progress * span;
        double initial_x = cur_offset;
        Workspace* current = swipe.current;
        Workspace* outgoing = swipe.target;
        int outgoing_offset = swipe.target_offset;
        Workspace* activated_target = nullptr;

        if (commit) {
            swipe.current->prepare_slide();
            output.set_active_workspace(swipe.target);
            swipe.target->activate();
            current = swipe.target;
            outgoing = swipe.current;
            outgoing_offset = dir * span;
            initial_x = cur_offset - outgoing_offset;
            activated_target = swipe.target;
        }

        Sliding slide{
            .current = current,
            .outgoing = outgoing,
            .outgoing_offset = outgoing_offset,
            .last_time = now,
        };
        const double max_speed = std::sqrt(slide.spring.config().stiffness) * std::abs(initial_x);
        const double clamped_v =
            (initial_x > 0.0) ? std::clamp(velocity, -max_speed, 0.0) : std::clamp(velocity, 0.0, max_speed);

        slide.spring.reset(initial_x, clamped_v);
        slide.spring.set_target(0.0);
        const bool settled = slide.spring.is_settled();
        m_state = slide;

        if (!output.compositor().config().animations().enabled || settled) {
            cancel();
        } else {
            apply_positions(current, outgoing, outgoing_offset, static_cast<int>(std::round(initial_x)));
            wlr_output_schedule_frame(output.raw());
        }
        return activated_target;
    }

    void WorkspaceAnimation::step(Output& output) noexcept {
        auto* s = std::get_if<Sliding>(&m_state);
        if (!s) {
            return;
        }

        const TimePoint now = Clock::now();
        const double dt = step_dt(s->last_time, now, 0.1, output.compositor().config().animations().slowdown);
        s->last_time = now;

        s->spring.advance(dt);

        if (s->spring.is_settled()) {
            cancel();
        } else {
            apply_positions(s->current, s->outgoing, s->outgoing_offset,
                            static_cast<int>(std::round(s->spring.value())));
            wlr_output_schedule_frame(output.raw());
        }
    }

    void WorkspaceAnimation::cancel() noexcept {
        if (std::holds_alternative<Idle>(m_state)) {
            return;
        }
        Workspace* current = nullptr;
        Workspace* secondary = nullptr;
        if (const auto* s = std::get_if<Sliding>(&m_state)) {
            current = s->current;
            secondary = s->outgoing;
        } else if (const auto* sw = std::get_if<Swiping>(&m_state)) {
            current = sw->current;
            secondary = sw->target;
        }
        m_state = Idle{};
        if (secondary && secondary != current) {
            secondary->deactivate();
        }
        if (current) {
            current->activate();
        }
    }

    ClosingWindow::~ClosingWindow() {
        if (m_tree) {
            m_tree->destroy();
        }
    }

    std::unique_ptr<ClosingWindow> ClosingWindow::capture(scene::Tree* parent, const Window& window,
                                                          const BorderConfig& border_cfg, double initial_progress) {
        if (!parent || !window.scene_tree()) {
            return nullptr;
        }
        const wlr_box box = window.visible_box();
        if (box.width <= 0 || box.height <= 0) {
            return nullptr;
        }

        auto closing = std::make_unique<ClosingWindow>();
        closing->m_tree = parent->create_tree();
        if (!closing->m_tree) {
            return nullptr;
        }
        closing->m_tree->set_accepts_input(false);
        closing->m_content_tree = closing->m_tree->create_tree();
        if (!closing->m_content_tree) {
            return nullptr;
        }

        int win_lx = 0;
        int win_ly = 0;
        static_cast<void>(window.scene_tree()->coords(win_lx, win_ly));

        if (const scene::Tree* clip_t = window.clip_target(); clip_t && clip_t->clip()) {
            int clip_lx = 0;
            int clip_ly = 0;
            static_cast<void>(clip_t->coords(clip_lx, clip_ly));
            wlr_box c = *clip_t->clip();
            c.x += clip_lx - win_lx;
            c.y += clip_ly - win_ly;
            closing->m_clip = c;
        }

        closing->m_box = box;
        closing->m_corner_radius = window.corner_radius();
        closing->m_corner_power = window.corner_power();
        closing->m_is_floating = window.is_floating();

        window.scene_tree()->for_each_buffer([&](scene::Buffer* src, int sx, int sy) {
            if (!src) {
                return;
            }
            scene::Buffer* clone = src->clone_into(closing->m_content_tree);
            if (!clone) {
                return;
            }

            closing->m_buffers.push_back(Buffer{
                .buffer = clone,
                .rel_x = sx - win_lx,
                .rel_y = sy - win_ly,
                .width = src->effective_width(),
                .height = src->effective_height(),
                .base_opacity = src->opacity(),
            });
        });

        if (closing->m_buffers.empty()) {
            return nullptr;
        }

        if (window.has_visible_borders()) {
            closing->m_border_width = border_cfg.width;
            closing->m_border_color = window.border_color(border_cfg);
            closing->m_border.init(closing->m_tree);
        }

        const double initial_p = std::clamp(initial_progress, 0.0, 1.0);
        closing->apply_transform(initial_p);
        closing->m_spring.reset(initial_p, 0.0);
        closing->m_spring.set_target(0.0);
        closing->m_last_time = Clock::now();
        return closing;
    }

    bool ClosingWindow::step(TimePoint now, double slowdown) noexcept {
        const double dt = step_dt(m_last_time, now, 0.05, slowdown);
        m_last_time = now;
        m_spring.advance(dt);

        if (m_spring.is_settled() || m_spring.value() <= 0.005) {
            return false;
        }

        apply_transform(m_spring.value());
        return true;
    }

    void ClosingWindow::apply_transform(double progress) noexcept {
        const double p = std::clamp(progress, 0.0, 1.0);
        const double scale = open_close_scale(p);
        const float opacity = static_cast<float>(p);

        const int scaled_w = scaled_extent(m_box.width, scale);
        const int scaled_h = scaled_extent(m_box.height, scale);

        const int render_x = m_box.x + center_offset(m_box.width, scaled_w);
        const int render_y = m_box.y + center_offset(m_box.height, scaled_h);
        m_tree->set_position(render_x, render_y);

        for (auto& cb : m_buffers) {
            cb.buffer->set_dest_size(scaled_extent(cb.width, scale), scaled_extent(cb.height, scale));
            cb.buffer->set_opacity(cb.base_opacity * opacity);
            cb.buffer->set_position(static_cast<int>(std::round(cb.rel_x * scale)),
                                    static_cast<int>(std::round(cb.rel_y * scale)));
        }

        if (m_clip && m_content_tree) {
            m_content_tree->set_clip(wlr_box{
                .x = static_cast<int>(std::round(m_clip->x * scale)),
                .y = static_cast<int>(std::round(m_clip->y * scale)),
                .width = scaled_extent(m_clip->width, scale),
                .height = scaled_extent(m_clip->height, scale),
            });
        }

        const float radius = static_cast<float>(m_corner_radius * scale);
        if (m_content_tree) {
            if (radius > 0.0f) {
                m_content_tree->set_round_clip(scene::RoundClip{
                    .box = {.x = 0, .y = 0, .width = scaled_w, .height = scaled_h},
                    .radius = radius,
                    .power = m_corner_power,
                    .border_overlap = m_border_width > 0 && m_border_color[3] >= 1.0f,
                });
            } else {
                m_content_tree->set_round_clip(std::nullopt);
            }
        }

        m_border.update(scaled_w, scaled_h, m_border_width, m_border_color, opacity, radius, m_corner_power);
    }

    void WindowAnimation::start_open(TimePoint now) noexcept {
        m_opening = true;
        m_open_spring.reset(0.0, 0.0);
        m_open_spring.set_target(1.0);
        m_last_time = now;
    }

    void WindowAnimation::finish_open() noexcept {
        m_opening = false;
        m_open_spring.reset(1.0, 0.0);
    }

    bool WindowAnimation::update_move(TimePoint now) noexcept {
        bool started = false;
        if (m_moving || m_base_x != m_target_x || m_base_y != m_target_y) {
            if (!m_moving) {
                m_spring_x.reset(m_base_x, 0.0);
                m_spring_y.reset(m_base_y, 0.0);
                if (!m_opening) {
                    m_last_time = now;
                }
                m_moving = true;
                started = true;
            }
            m_spring_x.set_target(m_target_x);
            m_spring_y.set_target(m_target_y);
            if (m_spring_x.is_settled() && m_spring_y.is_settled()) {
                m_moving = false;
            }
        }
        if (!m_moving) {
            m_spring_x.reset(m_target_x, 0.0);
            m_spring_y.reset(m_target_y, 0.0);
        }
        return started;
    }

    WindowAnimation::StepResult WindowAnimation::step(TimePoint now, double slowdown) noexcept {
        if (!m_moving && !m_opening) {
            return {};
        }

        const double dt = step_dt(m_last_time, now, 0.05, slowdown);
        m_last_time = now;

        if (m_moving) {
            m_spring_x.advance(dt);
            m_spring_y.advance(dt);

            if (m_spring_x.is_settled() && m_spring_y.is_settled()) {
                m_moving = false;
                m_spring_x.reset(m_target_x, 0.0);
                m_spring_y.reset(m_target_y, 0.0);
            }
        }

        m_base_x = m_moving ? static_cast<int>(std::round(m_spring_x.value())) : m_target_x;
        m_base_y = m_moving ? static_cast<int>(std::round(m_spring_y.value())) : m_target_y;

        bool opening_changed = false;
        if (m_opening) {
            opening_changed = true;
            m_open_spring.advance(dt);
            if (m_open_spring.is_settled()) {
                finish_open();
            }
        }

        return {
            .active = m_moving || m_opening,
            .opening_changed = opening_changed,
        };
    }

    bool WindowAnimation::snap() noexcept {
        const bool was_opening = m_opening;
        m_moving = false;
        m_opening = false;
        m_spring_x.reset(m_target_x, 0.0);
        m_spring_y.reset(m_target_y, 0.0);
        m_open_spring.reset(1.0, 0.0);
        m_base_x = m_target_x;
        m_base_y = m_target_y;
        return was_opening;
    }

}
