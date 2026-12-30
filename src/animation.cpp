#include "frost/animation.hpp"
#include "frost/compositor.hpp"
#include "frost/config.hpp"
#include "frost/output.hpp"
#include "frost/window.hpp"
#include "frost/workspace.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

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

    namespace {

        void deactivate_workspace(Workspace* ws) noexcept {
            if (ws) {
                ws->deactivate();
            }
        }

        [[nodiscard]] uint32_t max_workspace_id(const Output& output) noexcept {
            uint32_t max_id = 9;
            for (const auto& ws : output.workspaces()) {
                max_id = std::max(max_id, ws->id());
            }
            return max_id;
        }

    }

    void SlideStrip::reset_pair(Workspace* from, Workspace* to, int span, int outgoing_offset, double start_x,
                                double start_v) {
        m_span = span;
        m_current = to;
        m_entries.clear();
        if (from && from != to) {
            m_entries.push_back({.workspace = from, .offset = outgoing_offset});
        }
        if (to) {
            m_entries.push_back({.workspace = to, .offset = 0});
        }
        m_spring.reset(start_x, start_v);
        m_spring.set_target(0.0);
    }

    void SlideStrip::prune(Workspace* keep_a, Workspace* keep_b, EvictFn on_evict) noexcept {
        const double val = m_spring.value();
        const double vel = m_spring.velocity();
        const auto span_d = static_cast<double>(m_span);
        std::erase_if(m_entries, [&](const Entry& entry) noexcept {
            if (!entry.workspace || entry.workspace == keep_a || entry.workspace == keep_b) {
                return false;
            }
            const double screen_x = val + static_cast<double>(entry.offset);
            const bool exited_left = (screen_x <= -span_d) && (entry.offset <= -m_span) && (vel <= 0.0);
            const bool exited_right = (screen_x >= span_d) && (entry.offset >= m_span) && (vel >= 0.0);
            if (!exited_left && !exited_right) {
                return false;
            }
            if (on_evict) {
                on_evict(entry.workspace);
            }
            return true;
        });
    }

    void SlideStrip::transition(Workspace* from, uint32_t from_id, Workspace* to, uint32_t to_id, int span,
                                EvictFn on_evict) {
        if (m_span != span || m_current != from || m_entries.empty()) {
            if (on_evict) {
                for (const auto& entry : m_entries) {
                    if (entry.workspace && entry.workspace != from && entry.workspace != to) {
                        on_evict(entry.workspace);
                    }
                }
            }
            const int dir = (to_id > from_id) ? 1 : -1;
            reset_pair(from, to, span, -dir * span, static_cast<double>(dir * span), 0.0);
            return;
        }

        prune(from, to, on_evict);

        int shift = 0;
        const auto it = std::ranges::find_if(m_entries, [to](const Entry& entry) { return entry.workspace == to; });
        if (it != m_entries.end()) {
            shift = it->offset;
        } else {
            int min_offset = m_entries.front().offset;
            int max_offset = m_entries.front().offset;
            for (const auto& entry : m_entries) {
                min_offset = std::min(min_offset, entry.offset);
                max_offset = std::max(max_offset, entry.offset);
            }
            const int dir = (to_id > from_id) ? 1 : -1;
            shift = (dir > 0) ? (max_offset + span) : (min_offset - span);
            m_entries.push_back({.workspace = to, .offset = shift});
        }

        for (auto& entry : m_entries) {
            entry.offset -= shift;
        }

        const double start_x = m_spring.value() + static_cast<double>(shift);
        double start_v = m_spring.velocity();
        const double max_speed = std::sqrt(m_spring.config().stiffness) * std::abs(start_x);
        if (start_x > 0.0) {
            start_v = std::max(start_v, -max_speed);
        } else if (start_x < 0.0) {
            start_v = std::min(start_v, max_speed);
        }

        m_current = to;
        m_spring.reset(start_x, start_v);
        m_spring.set_target(0.0);
    }

    void SlideStrip::advance(double dt, EvictFn on_evict) noexcept {
        m_spring.advance(dt);
        prune(m_current, nullptr, on_evict);
    }

    void WorkspaceAnimation::apply_positions(Workspace* anchor, std::span<const SlideStrip::Entry> entries, int span,
                                             int current_x) noexcept {
        if (!anchor || span <= 0) {
            return;
        }
        const bool multi_output = anchor->output().compositor().outputs().size() > 1;
        for (const auto& entry : entries) {
            if (!entry.workspace) {
                continue;
            }
            const int ws_x = current_x + entry.offset;
            const bool visible = (ws_x > -span && ws_x < span);
            if (!visible) {
                entry.workspace->tree()->set_enabled(false);
                continue;
            }
            entry.workspace->tree()->set_position(ws_x, 0);
            entry.workspace->tree()->set_enabled(true);
            if (multi_output) {
                entry.workspace->apply_slide_clip(ws_x);
            } else {
                entry.workspace->clear_slide_clips();
            }
        }
        anchor->output().compositor().update_popup_positions();
    }

    void WorkspaceAnimation::apply_strip(const SlideStrip& strip) noexcept {
        apply_positions(strip.current(), strip.entries(), strip.span(), static_cast<int>(std::round(strip.value())));
    }

    void WorkspaceAnimation::start(Workspace& from, Workspace& to, int span) {
        if (&from == &to || span <= 0) {
            cancel();
            return;
        }

        const TimePoint now = Clock::now();
        if (auto* s = std::get_if<Sliding>(&m_state)) {
            const double dt =
                step_dt(s->last_time, now, 0.1, from.output().compositor().config().animations().slowdown);
            s->last_time = now;
            s->strip.advance(dt, deactivate_workspace);
            s->strip.transition(&from, from.id(), &to, to.id(), span, deactivate_workspace);
            if (s->strip.is_settled()) {
                cancel();
                return;
            }
            from.prepare_slide();
            to.activate();
            apply_strip(s->strip);
            return;
        }

        if (const auto* sw = std::get_if<Swiping>(&m_state)) {
            if (sw->target && sw->target != &from && sw->target != &to) {
                sw->target->deactivate();
            }
            if (sw->current && sw->current != &from && sw->current != &to) {
                sw->current->deactivate();
            }
        }

        const int dir = (to.id() > from.id()) ? 1 : -1;
        Sliding next{.last_time = now};
        next.strip.reset_pair(&from, &to, span, -dir * span, static_cast<double>(dir * span), 0.0);
        m_state = std::move(next);

        from.prepare_slide();
        to.activate();

        apply_strip(std::get<Sliding>(m_state).strip);
    }

    void WorkspaceAnimation::begin_swipe(Output& output) noexcept {
        Workspace& active = output.active_workspace();
        const int span = std::max(1, output.layout_box().width);

        if (auto* s = std::get_if<Sliding>(&m_state)) {
            const TimePoint now = Clock::now();
            const double dt = step_dt(s->last_time, now, 0.1, output.compositor().config().animations().slowdown);
            s->last_time = now;
            s->strip.advance(dt, deactivate_workspace);

            const double val = s->strip.value();
            if (s->strip.span() == span && s->strip.current() == &active && std::abs(val) < static_cast<double>(span)) {
                const uint32_t cur_id = active.id();
                const uint32_t max_id = max_workspace_id(output);

                const int expected_offset = (val < 0.0) ? span : -span;
                const bool has_neighbor = (val < 0.0) ? (cur_id < max_id) : (val > 0.0 && cur_id > 1);
                Workspace* neighbor = nullptr;
                if (has_neighbor) {
                    const uint32_t neighbor_id = (val < 0.0) ? (cur_id + 1) : (cur_id - 1);
                    for (const auto& entry : s->strip.entries()) {
                        if (entry.workspace && entry.workspace->id() == neighbor_id &&
                            entry.offset == expected_offset) {
                            neighbor = entry.workspace;
                            break;
                        }
                    }
                }

                if (val == 0.0 || neighbor != nullptr) {
                    const double velocity = s->strip.velocity();
                    auto prev = std::exchange(m_state, Idle{});
                    const auto& prev_slide = std::get<Sliding>(prev);
                    for (const auto& entry : prev_slide.strip.entries()) {
                        if (entry.workspace && entry.workspace != &active && entry.workspace != neighbor) {
                            entry.workspace->deactivate();
                        }
                    }
                    Swiping caught{
                        .current = &active,
                        .target = neighbor,
                        .target_offset = neighbor ? expected_offset : 0,
                        .progress = val / static_cast<double>(span),
                        .velocity = velocity,
                        .last_time = now,
                    };
                    m_state = caught;
                    const std::array<SlideStrip::Entry, 2> swipe_entries{
                        SlideStrip::Entry{.workspace = caught.current, .offset = 0},
                        SlideStrip::Entry{.workspace = caught.target, .offset = caught.target_offset},
                    };
                    apply_positions(caught.current, swipe_entries, span, static_cast<int>(std::round(val)));
                    return;
                }
            }
            cancel();
        } else if (is_busy()) {
            cancel();
        }

        m_state = Swiping{.current = &active};
    }

    void WorkspaceAnimation::update_swipe(Output& output, double dx, bool natural_scroll) {
        auto* sw = std::get_if<Swiping>(&m_state);
        if (!sw || !sw->current) {
            return;
        }

        constexpr double swipe_distance = 350.0;
        const double delta = (natural_scroll ? dx : -dx) / swipe_distance;
        const uint32_t cur_id = sw->current->id();
        const uint32_t max_id = max_workspace_id(output);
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
        const std::array<SlideStrip::Entry, 2> swipe_entries{
            SlideStrip::Entry{.workspace = sw->current, .offset = 0},
            SlideStrip::Entry{.workspace = sw->target, .offset = sw->target_offset},
        };
        apply_positions(sw->current, swipe_entries, span, offset);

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

    Workspace* WorkspaceAnimation::end_swipe(Output& output) {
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

        Sliding slide{.last_time = now};
        const double max_speed = std::sqrt(slide.strip.config().stiffness) * std::abs(initial_x);
        const double clamped_v =
            (initial_x > 0.0) ? std::clamp(velocity, -max_speed, 0.0) : std::clamp(velocity, 0.0, max_speed);

        slide.strip.reset_pair(outgoing, current, span, outgoing_offset, initial_x, clamped_v);
        const bool settled = slide.strip.is_settled();
        m_state = std::move(slide);

        if (!output.compositor().config().animations().enabled || settled) {
            cancel();
        } else {
            apply_strip(std::get<Sliding>(m_state).strip);
            wlr_output_schedule_frame(output.raw());
        }
        return activated_target;
    }

    void WorkspaceAnimation::step(Output& output) noexcept {
        auto* s = std::get_if<Sliding>(&m_state);
        if (!s) {
            return;
        }

        if (std::max(1, output.layout_box().width) != s->strip.span()) {
            cancel();
            return;
        }

        const TimePoint now = Clock::now();
        const double dt = step_dt(s->last_time, now, 0.1, output.compositor().config().animations().slowdown);
        s->last_time = now;

        s->strip.advance(dt, deactivate_workspace);

        if (s->strip.is_settled()) {
            cancel();
        } else {
            apply_strip(s->strip);
            wlr_output_schedule_frame(output.raw());
        }
    }

    void WorkspaceAnimation::cancel() noexcept {
        if (std::holds_alternative<Idle>(m_state)) {
            return;
        }
        auto prev = std::exchange(m_state, Idle{});
        if (const auto* s = std::get_if<Sliding>(&prev)) {
            Workspace* current = s->strip.current();
            for (const auto& entry : s->strip.entries()) {
                if (entry.workspace && entry.workspace != current) {
                    entry.workspace->deactivate();
                }
            }
            if (current) {
                current->activate();
            }
        } else if (const auto* sw = std::get_if<Swiping>(&prev)) {
            if (sw->target && sw->target != sw->current) {
                sw->target->deactivate();
            }
            if (sw->current) {
                sw->current->activate();
            }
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

        if (window.has_visible_shadow()) {
            closing->m_shadow_active = window.is_activated();
            closing->m_shadow.init(closing->m_tree);
            if (!window.is_floating()) {
                if (const Output* out = window.output(); out && out->is_enabled()) {
                    if (const wlr_box out_box = out->layout_box(); out_box.width > 0 && out_box.height > 0) {
                        closing->m_output_box = out_box;
                    }
                }
            }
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
        std::optional<wlr_box> shadow_clip;
        if (m_output_box) {
            shadow_clip = wlr_box{
                .x = m_output_box->x - render_x,
                .y = m_output_box->y - render_y,
                .width = m_output_box->width,
                .height = m_output_box->height,
            };
        }
        m_shadow.update(scaled_w, scaled_h, m_border_width, opacity, m_shadow_active, radius, m_corner_power,
                        shadow_clip ? &*shadow_clip : nullptr, scale);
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
                m_base_x = m_target_x;
                m_base_y = m_target_y;
            } else {
                m_base_x = static_cast<int>(std::round(m_spring_x.value()));
                m_base_y = static_cast<int>(std::round(m_spring_y.value()));
            }
        }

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
