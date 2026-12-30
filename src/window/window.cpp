#include "frost/window.hpp"
#include "frost/compositor.hpp"
#include "frost/input.hpp"
#include "frost/log.hpp"
#include "frost/output.hpp"
#include "frost/workspace.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace frost {

    namespace {

        [[nodiscard]] Workspace* initial_workspace(Compositor& compositor) noexcept {
            Output* out = compositor.focused_output();
            return out ? &out->active_workspace() : nullptr;
        }

        [[nodiscard]] constexpr wlr_box centered_box(const wlr_box& area, int width, int height) noexcept {
            return {
                .x = area.x + ((area.width - width) / 2),
                .y = area.y + ((area.height - height) / 2),
                .width = width,
                .height = height,
            };
        }

    }

    Window::Window(Compositor& compositor, const char* title, const char* app_id)
        : m_compositor(compositor), m_workspace(initial_workspace(compositor)), m_id(compositor.next_window_id()),
          m_workspace_id(m_workspace ? m_workspace->id() : 1), m_title(title ? title : ""),
          m_app_id(app_id ? app_id : "") {}

    Window::~Window() {
        cancel_bell_timer();
        if (m_ext_toplevel_handle) {
            wlr_ext_foreign_toplevel_handle_v1_destroy(m_ext_toplevel_handle);
            m_ext_toplevel_handle = nullptr;
        }
        if (m_scene_tree) {
            m_scene_tree->set_window(nullptr);
        }
    }

    scene::Tree* Window::initial_parent_tree() const noexcept {
        return m_workspace ? m_workspace->tree() : m_compositor.scene().windows();
    }

    void Window::attach_scene_tree(scene::Tree* tree) noexcept {
        m_scene_tree = tree;
        m_scene_tree->set_window(this);
        m_border.init(m_scene_tree);
        m_shadow.init(m_scene_tree);
    }

    void Window::clamp_size(int& w, int& h, int min_w, int min_h, int max_w, int max_h) noexcept {
        w = std::max(w, min_w);
        h = std::max(h, min_h);
        if (max_w >= std::max(1, min_w)) {
            w = std::min(w, max_w);
        }
        if (max_h >= std::max(1, min_h)) {
            h = std::min(h, max_h);
        }
    }

    std::pair<int, int> Window::anchored_resize_position(int w, int h) const noexcept {
        const int x = (m_resize_edges & WLR_EDGE_LEFT) ? (m_grab_box.x + m_grab_box.width - w) : m_grab_box.x;
        const int y = (m_resize_edges & WLR_EDGE_TOP) ? (m_grab_box.y + m_grab_box.height - h) : m_grab_box.y;
        return {x, y};
    }

    void Window::on_map() {
        before_map();
        log_debug("window mapped: '{}' [{}]", m_title, m_app_id);
        m_scene_tree->set_enabled(true);

        const auto state = foreign_toplevel_state();
        m_ext_toplevel_handle = wlr_ext_foreign_toplevel_handle_v1_create(m_compositor.foreign_toplevel_list(), &state);

        m_compositor.map_window(this);
        if (m_placed) {
            m_animation.set_has_initial_position(true);
        }
        m_committed_width = surface()->current.width;
        m_committed_height = surface()->current.height;
        if (can_animate() && !m_fullscreen) {
            start_open_animation();
        } else {
            update_borders();
        }
        after_map();
    }

    void Window::on_unmap() {
        const double open_progress = m_animation.open_progress();
        if (m_animation.is_opening()) {
            reset_open_transform();
        }

        clear_slide_clip();
        if (m_workspace) {
            m_workspace->add_closing_window(this, open_progress);
        }
        m_scene_tree->set_enabled(false);

        clear_layout_clip();
        snap_animation();
        m_animation.set_has_initial_position(false);
        if (m_ext_toplevel_handle) {
            wlr_ext_foreign_toplevel_handle_v1_destroy(m_ext_toplevel_handle);
            m_ext_toplevel_handle = nullptr;
        }

        if (m_fullscreen) {
            m_fullscreen = false;
            reparent_to_workspace();
        }
        m_maximized = false;
        m_floating = false;
        m_floating_override = false;
        reset_placement_state();
        m_floating_box = {};
        m_committed_width = 0;
        m_committed_height = 0;
        m_border_width = 0;
        m_border_height = 0;
        m_activated = false;
        m_urgent = false;
        cancel_bell_timer();
        m_border.hide();
        m_shadow.hide();
        if (auto* target = clip_target()) {
            target->set_round_clip(std::nullopt);
        }

        log_debug("window unmapped: '{}' [{}]", m_title, m_app_id);
        m_compositor.unmap_window(this);
    }

    void Window::finish_commit(int old_x, int old_y) {
        if (is_mapped()) {
            const auto* s = surface();
            const bool size_changed =
                (s->current.width != m_committed_width || s->current.height != m_committed_height);
            const bool pos_changed = (m_animation.base_x() != old_x || m_animation.base_y() != old_y);
            m_committed_width = s->current.width;
            m_committed_height = s->current.height;
            if (m_animation.is_opening()) {
                apply_open_transform();
            } else {
                update_clip();
                if (const wlr_box box = visible_box(); box.width != m_border_width || box.height != m_border_height) {
                    update_borders();
                }
            }
            if ((size_changed || pos_changed) && !is_resizing()) {
                m_compositor.update_cursor_focus();
            }
        }
    }

    void Window::check_center() noexcept {
        if (is_mapped() && is_floating() && !m_placed && m_workspace && !is_pending_center()) {
            center(m_workspace->output().usable_area());
        }
    }

    void Window::on_destroy() {
        m_compositor.remove_window(this);
    }

    void Window::toggle_maximize() {
        if (m_fullscreen) {
            return;
        }
        m_compositor.input().cursor().cancel_grab(this);

        save_floating_box();

        m_maximized = !m_maximized;
        reset_placement_state();
        apply_maximized(m_maximized);
        if (is_floating()) {
            clear_layout_clip();
        }
        if (is_mapped()) {
            m_compositor.dismiss_popups(m_scene_tree);
            restore_floating_box();
            if (m_workspace) {
                m_workspace->arrange();
            }
            m_compositor.refocus();
        }
    }

    void Window::save_floating_box() noexcept {
        if (is_mapped() && is_floating() && m_placed && !is_pending_center() && !is_pending_move()) {
            m_floating_box = geometry_box();
            m_floating_box.x = m_animation.target_x();
            m_floating_box.y = m_animation.target_y();
        }
    }

    void Window::reset_placement_state() noexcept {
        m_placed = false;
        m_resize_edges = WLR_EDGE_NONE;
        clear_pending_serials();
    }

    void Window::restore_floating_box() noexcept {
        if (!is_mapped() || !is_floating()) {
            return;
        }
        if (m_floating_box.width > 0 && m_floating_box.height > 0) {
            m_placed = true;
            if (m_workspace) {
                const wlr_box& usable = m_workspace->output().usable_area();
                wlr_box intersection{};
                if (usable.width > 0 && usable.height > 0 &&
                    !wlr_box_intersection(&intersection, &m_floating_box, &usable)) {
                    m_floating_box = centered_box(usable, std::min(m_floating_box.width, usable.width),
                                                  std::min(m_floating_box.height, usable.height));
                }
            }
            set_geometry(m_floating_box);
            return;
        }

        request_default_floating_size();
    }

    void Window::set_floating(bool floating) {
        m_compositor.input().cursor().cancel_grab(this);
        save_floating_box();
        m_floating = floating;
        reset_placement_state();
        apply_tiled((!m_fullscreen && (!m_floating || m_maximized)) ? tiled_edges : 0);
        if (is_floating()) {
            clear_layout_clip();
        }
        if (is_mapped()) {
            m_compositor.dismiss_popups(m_scene_tree);
            restore_floating_box();
            if (m_workspace) {
                m_workspace->arrange();
            } else {
                update_borders();
            }
            m_compositor.refocus();
        } else {
            update_borders();
        }
    }

    void Window::set_floating_in_grab(bool floating, const wlr_box& box) noexcept {
        m_floating_override = true;
        m_floating_box = box;
        m_floating = floating;
        if (floating) {
            m_placed = true;
            clear_layout_clip();
            apply_tiled(0);
            set_position(box.x, box.y);
        } else {
            reset_placement_state();
            apply_tiled(tiled_edges);
        }
        update_borders();
    }

    void Window::toggle_floating() {
        if (m_fullscreen) {
            return;
        }

        const bool floating = !is_floating();
        m_floating_override = true;
        if (floating && m_floating_box.width <= 0 && m_floating_box.height <= 0 && is_mapped() && m_workspace) {
            const wlr_box& usable = m_workspace->output().usable_area();
            const wlr_box cur = visible_box();
            const bool keep_size = !m_maximized && !m_workspace->is_solitary() && cur.width > 0 && cur.height > 0;
            const int w = keep_size ? std::min(cur.width, usable.width) : std::max(1, (usable.width * 3) / 4);
            const int h = keep_size ? std::min(cur.height, usable.height) : std::max(1, (usable.height * 3) / 4);
            m_floating_box = centered_box(usable, w, h);
        }
        if (m_maximized) {
            m_maximized = false;
            apply_maximized(false);
        }
        set_floating(floating);
    }

    void Window::set_fullscreen(bool fullscreen, Output* target_output) {
        if (target_output && !target_output->is_enabled()) {
            target_output = nullptr;
        }
        const bool output_changed = fullscreen && target_output && target_output != output();
        if (m_fullscreen == fullscreen && !output_changed) {
            schedule_configure();
            return;
        }
        m_compositor.input().cursor().cancel_grab(this);

        save_floating_box();

        const bool was_fullscreen = m_fullscreen;
        const bool was_focused = is_mapped() && m_compositor.focused_window() == this;
        m_fullscreen = fullscreen;
        reset_placement_state();

        if (is_mapped()) {
            m_compositor.dismiss_popups(m_scene_tree);
        }

        Workspace* old_ws = m_workspace;
        if (output_changed) {
            set_workspace(&target_output->active_workspace());
        }

        if (m_fullscreen) {
            if (m_animation.is_opening()) {
                reset_open_transform();
            }
            if (!was_fullscreen) {
                apply_fullscreen(true);
            } else {
                schedule_configure();
            }
        } else {
            if (!m_slide_hidden) {
                m_scene_tree->set_enabled(true);
            }
            reparent_to_workspace();
            apply_fullscreen(false);
        }
        if (is_floating()) {
            clear_layout_clip();
        }

        if (is_mapped()) {
            if (output_changed && old_ws) {
                old_ws->arrange();
            }
            restore_floating_box();
            if (m_fullscreen && m_workspace) {
                m_workspace->promote(this);
            }
            if (m_workspace) {
                m_workspace->arrange();
            }
            if (output_changed && was_focused) {
                m_compositor.focus_window(this);
            } else {
                m_compositor.refocus();
            }
        } else if (m_workspace) {
            const wlr_box bounds =
                m_fullscreen ? m_workspace->output().layout_box() : m_workspace->output().usable_area();
            set_bounds(bounds.width, bounds.height);
            if (m_fullscreen) {
                set_geometry(bounds);
            }
        }
        update_borders();
    }

    bool Window::can_animate() const noexcept {
        if (!m_compositor.config().animations().enabled) {
            return false;
        }
        if (!is_mapped() || !m_animation.has_initial_position()) {
            return false;
        }
        if (is_grabbed() || m_resizing || m_resize_edges != WLR_EDGE_NONE) {
            return false;
        }
        if (m_compositor.is_workspace_swiping() || m_compositor.is_locked()) {
            return false;
        }
        if (!m_workspace || m_workspace->is_resizing()) {
            return false;
        }
        Output& out = m_workspace->output();
        if (!out.is_enabled()) {
            return false;
        }
        return m_workspace == &out.active_workspace();
    }

    void Window::start_open_animation() noexcept {
        m_animation.start_open(Clock::now());
        apply_open_transform();
        if (auto* out = output(); out && out->raw()) {
            wlr_output_schedule_frame(out->raw());
        }
    }

    void Window::apply_open_transform() noexcept {
        const wlr_box box = visible_box();
        if (m_animation.is_opening() && (box.width <= 0 || box.height <= 0)) {
            return;
        }

        const double p = m_animation.open_progress();
        const double scale = open_close_scale(p);
        const float opacity = static_cast<float>(p);

        update_clip();

        const wlr_surface* main_surface = surface();
        const int fallback_w = m_committed_width > 0 ? m_committed_width : box.width;
        const int fallback_h = m_committed_height > 0 ? m_committed_height : box.height;

        m_scene_tree->for_each_buffer([&](scene::Buffer* buffer, int, int) {
            if (!buffer) {
                return;
            }
            wlr_surface* surf = buffer->surface();
            float base_alpha = 1.0f;
            if (surf) {
                if (const auto* sub = wlr_subsurface_try_from_wlr_surface(surf); sub && buffer->parent()) {
                    buffer->parent()->set_position(static_cast<int>(std::round(sub->current.x * scale)),
                                                   static_cast<int>(std::round(sub->current.y * scale)));
                }
                if (const auto* state = wlr_alpha_modifier_v1_get_surface_state(surf)) {
                    base_alpha = static_cast<float>(state->multiplier);
                }
            }

            int orig_w = 0;
            int orig_h = 0;
            if (surf) {
                orig_w = surf->current.width > 0 ? surf->current.width : (surf == main_surface ? fallback_w : 0);
                orig_h = surf->current.height > 0 ? surf->current.height : (surf == main_surface ? fallback_h : 0);
            } else if (buffer->raw_buffer()) {
                orig_w = buffer->raw_buffer()->width;
                orig_h = buffer->raw_buffer()->height;
            }

            if (orig_w > 0 && orig_h > 0) {
                buffer->set_dest_size(scaled_extent(orig_w, scale), scaled_extent(orig_h, scale));
            }
            buffer->set_opacity(base_alpha * opacity);
        });

        if (is_mapped()) {
            update_borders();
        }

        move_scene_tree(m_animation.base_x(), m_animation.base_y());
    }

    void Window::reset_open_transform() noexcept {
        m_animation.finish_open();
        apply_open_transform();
    }

    void Window::move_scene_tree(int x, int y) noexcept {
        m_animation.set_base(x, y);

        int render_x = x;
        int render_y = y;
        if (m_animation.is_opening()) {
            const wlr_box box = visible_box();
            const double scale = open_close_scale(m_animation.open_progress());
            const int scaled_w = scaled_extent(box.width, scale);
            const int scaled_h = scaled_extent(box.height, scale);
            render_x = x + center_offset(box.width, scaled_w);
            render_y = y + center_offset(box.height, scaled_h);
        }

        if (m_scene_tree->x() == render_x && m_scene_tree->y() == render_y) {
            return;
        }
        m_scene_tree->set_position(render_x, render_y);
        m_compositor.update_popup_positions(m_scene_tree);
        if (is_mapped() && !is_floating() && !m_slide_clip && m_shadow.is_enabled() && has_visible_shadow()) {
            const wlr_box box = visible_box();
            const double p = m_animation.open_progress();
            const double scale = open_close_scale(p);
            sync_shadow(scaled_extent(box.width, scale), scaled_extent(box.height, scale), render_x, render_y, p, scale,
                        has_visible_borders());
        }
    }

    void Window::apply_animated_position() noexcept {
        if (!can_animate()) {
            static_cast<void>(snap_animation_state());
        } else {
            if (m_animation.update_move(Clock::now())) {
                if (auto* out = output(); out && out->raw()) {
                    wlr_output_schedule_frame(out->raw());
                }
            }
            if (!m_animation.is_moving()) {
                move_scene_tree(m_animation.target_x(), m_animation.target_y());
            }
        }

        if (is_mapped()) {
            m_animation.set_has_initial_position(true);
        }
    }

    bool Window::snap_animation_state() noexcept {
        if (m_animation.snap()) {
            apply_open_transform();
            return true;
        }
        move_scene_tree(m_animation.target_x(), m_animation.target_y());
        return false;
    }

    void Window::snap_animation() noexcept {
        const bool had_pending_move = is_pending_move();
        clear_pending_move();
        const bool was_opening = snap_animation_state();
        if (had_pending_move && !was_opening) {
            update_clip();
            update_borders();
        }
    }

    bool Window::step_animation(TimePoint now) noexcept {
        if (!m_animation.is_active()) {
            return false;
        }
        const auto result = m_animation.step(now, m_compositor.config().animations().slowdown);
        if (result.opening_changed) {
            apply_open_transform();
        } else {
            move_scene_tree(m_animation.base_x(), m_animation.base_y());
        }
        return result.active;
    }

    void Window::set_position(int x, int y) noexcept {
        if (!m_animation.is_active() && m_animation.target_x() == x && m_animation.target_y() == y &&
            m_animation.base_x() == x && m_animation.base_y() == y) {
            if (is_mapped()) {
                m_animation.set_has_initial_position(true);
            }
            return;
        }

        m_animation.set_target(x, y);

        const bool had_pending_move = is_pending_move();
        clear_pending_move();

        configure_position(x, y);

        apply_animated_position();
        if (had_pending_move) {
            update_clip();
            update_borders();
        }
    }

    void Window::set_geometry(const wlr_box& box) noexcept {
        if (is_grabbed() && !is_resizing()) {
            return;
        }
        if (!m_resizing) {
            m_resize_edges = WLR_EDGE_NONE;
        }
        if (!is_floating()) {
            m_assigned_width = std::max(1, box.width);
            m_assigned_height = std::max(1, box.height);
        } else {
            m_assigned_width = 0;
            m_assigned_height = 0;
        }
        m_animation.set_target(box.x, box.y);
        if (configure_geometry(box)) {
            return;
        }
        clear_pending_move();
        apply_animated_position();
        if (m_animation.is_opening()) {
            apply_open_transform();
        } else {
            update_clip();
            update_borders();
        }
    }

    void Window::set_activated(bool activated) noexcept {
        if (m_activated == activated) {
            return;
        }
        m_activated = activated;
        cancel_bell_timer();
        if (activated && std::exchange(m_urgent, false) && m_workspace) {
            m_workspace->update_urgency();
        }
        apply_activated(activated);
        update_borders();
    }

    void Window::set_urgent(bool urgent) noexcept {
        if (urgent && (!is_mapped() || m_activated)) {
            return;
        }
        if (m_urgent == urgent) {
            return;
        }
        m_urgent = urgent;
        update_borders();
        if (m_workspace) {
            m_workspace->update_urgency();
        }
    }

    void Window::notify_urgent() noexcept {
        if (!is_mapped()) {
            return;
        }
        if (m_activated) {
            flash_urgent();
        } else {
            set_urgent(true);
        }
    }

    void Window::flash_urgent() noexcept {
        constexpr int flash_duration_ms = 180;
        if (!m_bell_timer) {
            wl_event_loop* loop = wl_display_get_event_loop(m_compositor.display());
            if (loop) {
                m_bell_timer = wl_event_loop_add_timer(
                    loop,
                    [](void* data) {
                        auto* self = static_cast<Window*>(data);
                        self->cancel_bell_timer();
                        self->update_borders();
                        return 0;
                    },
                    this);
            }
        }
        if (m_bell_timer) {
            wl_event_source_timer_update(m_bell_timer, flash_duration_ms);
            update_borders();
        }
    }

    void Window::cancel_bell_timer() noexcept {
        if (m_bell_timer) {
            wl_event_source_remove(m_bell_timer);
            m_bell_timer = nullptr;
        }
    }

    const LayoutConfig& Window::layout_config() const noexcept {
        return m_compositor.config().layout(m_workspace ? m_workspace->id() : m_workspace_id);
    }

    const std::array<float, 4>& Window::border_color(const BorderConfig& cfg) const noexcept {
        if (m_urgent || m_bell_timer) {
            return cfg.urgent_color;
        }
        return m_activated ? cfg.active_color : cfg.inactive_color;
    }

    bool Window::is_smart_borderless() const noexcept {
        return layout_config().gaps.smart &&
               (m_maximized || (is_tiled() && (!m_workspace || m_workspace->is_solitary())));
    }

    bool Window::has_visible_borders() const noexcept {
        if (m_fullscreen || is_pending_center() || (is_pending_move() && !m_border.is_enabled())) {
            return false;
        }
        const auto& border_cfg = layout_config().border;
        if (border_cfg.width <= 0 || border_color(border_cfg)[3] <= 0.0f) {
            return false;
        }
        return !is_smart_borderless();
    }

    bool Window::has_visible_shadow() const noexcept {
        if (m_fullscreen || is_pending_center() ||
            (is_pending_move() && !m_border.is_enabled() && !m_shadow.is_enabled())) {
            return false;
        }
        if (m_workspace && m_workspace->is_occluded_tiled(this)) {
            return false;
        }
        return !is_smart_borderless();
    }

    int Window::corner_radius() const noexcept {
        if (m_fullscreen || is_smart_borderless()) {
            return 0;
        }
        return std::max(0, m_compositor.config().decoration().rounding.radius);
    }

    float Window::corner_power() const noexcept {
        return m_compositor.config().decoration().rounding.power;
    }

    void Window::update_round_clip() noexcept {
        scene::Tree* target = clip_target();
        if (!target) {
            return;
        }
        const int radius = corner_radius();
        if (!is_mapped() || radius <= 0) {
            target->set_round_clip(std::nullopt);
            return;
        }
        const wlr_box box = visible_box();
        if (box.width <= 0 || box.height <= 0) {
            target->set_round_clip(std::nullopt);
            return;
        }
        const double scale = m_animation.is_opening() ? open_close_scale(m_animation.open_progress()) : 1.0;
        const auto [gx, gy] = geometry_offset();
        const auto& border_cfg = layout_config().border;
        target->set_round_clip(scene::RoundClip{
            .box =
                {
                    .x = static_cast<int>(std::round(gx * scale)),
                    .y = static_cast<int>(std::round(gy * scale)),
                    .width = scaled_extent(box.width, scale),
                    .height = scaled_extent(box.height, scale),
                },
            .radius = static_cast<float>(radius * scale),
            .power = corner_power(),
            .border_overlap = has_visible_borders() && border_color(border_cfg)[3] >= 1.0f,
        });
    }

    std::optional<wlr_box> Window::shadow_clip(int render_x, int render_y) const noexcept {
        std::optional<wlr_box> clip = m_slide_clip;
        if (!is_floating()) {
            if (const Output* out = output(); out && out->is_enabled()) {
                const wlr_box out_box = out->layout_box();
                if (out_box.width > 0 && out_box.height > 0) {
                    const wlr_box out_clip{
                        .x = out_box.x - render_x,
                        .y = out_box.y - render_y,
                        .width = out_box.width,
                        .height = out_box.height,
                    };
                    if (clip) {
                        wlr_box combined{};
                        if (!wlr_box_intersection(&combined, &*clip, &out_clip)) {
                            return wlr_box{};
                        }
                        clip = combined;
                    } else {
                        clip = out_clip;
                    }
                }
            }
        }
        return clip;
    }

    void Window::sync_shadow(int w, int h, int render_x, int render_y, double p, double scale,
                             bool show_borders) noexcept {
        const auto sclip = shadow_clip(render_x, render_y);
        const int bw = show_borders ? layout_config().border.width : 0;
        const float radius = static_cast<float>(corner_radius() * scale);
        m_shadow.update(w, h, bw, static_cast<float>(p), m_activated, radius, corner_power(), sclip ? &*sclip : nullptr,
                        scale);
    }

    void Window::update_borders() noexcept {
        if (!is_mapped()) {
            m_border.hide();
            m_shadow.hide();
            update_round_clip();
            return;
        }
        if (!m_fullscreen &&
            (is_pending_center() || (is_pending_move() && !m_border.is_enabled() && !m_shadow.is_enabled()))) {
            return;
        }

        const wlr_box box = visible_box();
        m_border_width = box.width;
        m_border_height = box.height;

        update_round_clip();

        const double p = m_animation.open_progress();
        const double scale = open_close_scale(p);
        const int scaled_w = scaled_extent(m_border_width, scale);
        const int scaled_h = scaled_extent(m_border_height, scale);
        const auto& border_cfg = layout_config().border;
        const float radius = static_cast<float>(corner_radius() * scale);
        const float power = corner_power();
        const wlr_box* slide_clip = m_slide_clip ? &*m_slide_clip : nullptr;
        const bool show_borders = has_visible_borders();

        if (show_borders) {
            const auto& color = border_color(border_cfg);
            m_border.update(scaled_w, scaled_h, border_cfg.width, color, static_cast<float>(p), radius, power,
                            slide_clip);
        } else {
            m_border.hide();
        }

        if (has_visible_shadow()) {
            const int render_x =
                m_animation.base_x() + (m_animation.is_opening() ? center_offset(m_border_width, scaled_w) : 0);
            const int render_y =
                m_animation.base_y() + (m_animation.is_opening() ? center_offset(m_border_height, scaled_h) : 0);
            sync_shadow(scaled_w, scaled_h, render_x, render_y, p, scale, show_borders);
        } else {
            m_shadow.hide();
        }
    }

    std::optional<wlr_box> Window::layout_clip() const noexcept {
        if (is_floating() || m_assigned_width <= 0 || m_assigned_height <= 0 || is_pending_move()) {
            return std::nullopt;
        }
        return wlr_box{.x = 0, .y = 0, .width = m_assigned_width, .height = m_assigned_height};
    }

    void Window::clear_layout_clip() noexcept {
        if (m_assigned_width == 0 && m_assigned_height == 0) {
            return;
        }
        m_assigned_width = 0;
        m_assigned_height = 0;
        update_clip();
    }

    void Window::update_clip() noexcept {
        scene::Tree* target = clip_target();
        if (!target) {
            return;
        }

        const double scale = m_animation.is_opening() ? open_close_scale(m_animation.open_progress()) : 1.0;
        const auto [gx, gy] = geometry_offset();
        if (target != m_scene_tree) {
            target->set_position(-static_cast<int>(std::round(gx * scale)), -static_cast<int>(std::round(gy * scale)));
        }

        std::optional<wlr_box> clip = layout_clip();
        if (m_slide_clip) {
            if (clip) {
                wlr_box combined{};
                if (!wlr_box_intersection(&combined, &*clip, &*m_slide_clip)) {
                    target->set_clip(wlr_box{});
                    update_round_clip();
                    return;
                }
                clip = combined;
            } else {
                clip = m_slide_clip;
            }
        }

        if (!clip) {
            target->set_clip(std::nullopt);
            update_round_clip();
            return;
        }

        const wlr_box surf_clip{
            .x = static_cast<int>(std::round((clip->x + gx) * scale)),
            .y = static_cast<int>(std::round((clip->y + gy) * scale)),
            .width = scaled_extent(clip->width, scale),
            .height = scaled_extent(clip->height, scale),
        };
        target->set_clip(surf_clip);
        update_round_clip();
    }

    void Window::set_slide_clip(const wlr_box& output_box, int ws_offset_x) noexcept {
        if (!is_mapped() || !m_scene_tree || output_box.width <= 0 || output_box.height <= 0) {
            return;
        }
        if (!m_scene_tree->enabled() && !m_slide_hidden) {
            return;
        }

        const wlr_box local_clip{
            .x = output_box.x - (ws_offset_x + m_animation.base_x()),
            .y = output_box.y - m_animation.base_y(),
            .width = output_box.width,
            .height = output_box.height,
        };

        const wlr_box geo = visible_box();
        const auto lclip = layout_clip();
        const int bw = has_visible_borders() ? layout_config().border.width : 0;
        int min_x = -bw;
        int min_y = -bw;
        int max_x = geo.width + bw;
        int max_y = geo.height + bw;
        if (has_visible_shadow()) {
            const int pad = Shadow::default_softness;
            min_x = std::min(min_x, -bw + Shadow::default_offset_x - pad);
            min_y = std::min(min_y, -bw + Shadow::default_offset_y - pad);
            max_x = std::max(max_x, geo.width + bw + Shadow::default_offset_x + pad);
            max_y = std::max(max_y, geo.height + bw + Shadow::default_offset_y + pad);
        }
        if (!lclip) {
            const auto [gx, gy] = geometry_offset();
            const auto* s = surface();
            const int surf_w = (s && s->current.width > 0) ? s->current.width : geo.width;
            const int surf_h = (s && s->current.height > 0) ? s->current.height : geo.height;
            min_x = std::min(min_x, -gx);
            min_y = std::min(min_y, -gy);
            max_x = std::max(max_x, surf_w - gx);
            max_y = std::max(max_y, surf_h - gy);
        }
        const wlr_box outer{
            .x = min_x,
            .y = min_y,
            .width = std::max(0, max_x - min_x),
            .height = std::max(0, max_y - min_y),
        };

        wlr_box visible{};
        if (!wlr_box_intersection(&visible, &outer, &local_clip)) {
            m_slide_clip = local_clip;
            m_slide_hidden = true;
            m_scene_tree->set_enabled(false);
            return;
        }

        m_slide_clip = local_clip;
        if (m_slide_hidden) {
            m_slide_hidden = false;
            m_scene_tree->set_enabled(true);
        }
        update_clip();
        update_borders();
    }

    void Window::clear_slide_clip() noexcept {
        if (!m_slide_clip && !m_slide_hidden) {
            return;
        }
        m_slide_clip.reset();
        update_clip();
        if (m_slide_hidden) {
            m_slide_hidden = false;
            if (m_scene_tree) {
                m_scene_tree->set_enabled(true);
            }
        }
        update_borders();
    }

    wlr_box Window::geometry_box() const noexcept {
        const auto [pref_w, pref_h] = preferred_size();
        const auto* s = surface();
        const int surf_w = (s && s->current.width > 0) ? s->current.width : m_committed_width;
        const int surf_h = (s && s->current.height > 0) ? s->current.height : m_committed_height;
        return {
            .x = m_animation.base_x(),
            .y = m_animation.base_y(),
            .width = pref_w > 0 ? pref_w : surf_w,
            .height = pref_h > 0 ? pref_h : surf_h,
        };
    }

    wlr_box Window::visible_box() const noexcept {
        wlr_box box = geometry_box();
        if (const auto clip = layout_clip()) {
            if (box.width > 0) {
                box.width = std::min(box.width, clip->width);
            }
            if (box.height > 0) {
                box.height = std::min(box.height, clip->height);
            }
        }
        return box;
    }

    wlr_box Window::target_box() const noexcept {
        if (!is_floating() && m_assigned_width > 0 && m_assigned_height > 0) {
            return {
                .x = m_animation.target_x(),
                .y = m_animation.target_y(),
                .width = m_assigned_width,
                .height = m_assigned_height,
            };
        }
        wlr_box box = visible_box();
        box.x = m_animation.target_x();
        box.y = m_animation.target_y();
        return box;
    }

    void Window::center(const wlr_box& area) noexcept {
        const wlr_box box = geometry_box();
        if (box.width <= 0 || box.height <= 0) {
            return;
        }
        m_placed = true;
        const wlr_box centered = centered_box(area, box.width, box.height);
        set_position(centered.x, centered.y);
    }

    bool Window::is_grabbed() const noexcept {
        return m_compositor.input().cursor().grabbed_window() == this;
    }

    bool Window::is_resizing() const noexcept {
        return m_resizing || (m_workspace && m_workspace->is_resizing());
    }

    void Window::prepare_grab() noexcept {
        m_compositor.dismiss_popups();
        clear_pending_center();
        if (is_floating()) {
            m_placed = true;
        }
        if (m_animation.is_moving() || is_pending_move()) {
            set_position(m_animation.base_x(), m_animation.base_y());
        } else if (m_animation.is_opening()) {
            reset_open_transform();
        }
        m_resize_edges = WLR_EDGE_NONE;
        clear_pending_serials();
    }

    void Window::begin_resize(uint32_t edges, const wlr_box& grab_box) noexcept {
        m_grab_box = grab_box;
        m_resize_edges = edges;
        m_resizing = (edges != WLR_EDGE_NONE);
        start_resizing();
    }

    void Window::finish_resize() noexcept {
        if (m_resizing) {
            m_resizing = false;
            end_resizing();
        }
    }

    Output* Window::output() const noexcept {
        return m_workspace ? &m_workspace->output() : nullptr;
    }

    std::optional<pid_t> Window::pid() const noexcept {
        if (const wlr_surface* surf = surface(); surf && surf->resource) {
            if (wl_client* client = wl_resource_get_client(surf->resource)) {
                pid_t client_pid = 0;
                wl_client_get_credentials(client, &client_pid, nullptr, nullptr);
                if (client_pid > 0) {
                    return client_pid;
                }
            }
        }
        return std::nullopt;
    }

    void Window::set_output(Output* output) noexcept {
        if (this->output() == output) {
            return;
        }
        Workspace* old_ws = m_workspace;
        set_workspace(output ? &output->active_workspace() : nullptr);
        if (is_mapped()) {
            if (old_ws) {
                old_ws->arrange();
            }
            if (m_workspace) {
                m_workspace->arrange();
            }
        }
    }

    void Window::set_workspace(Workspace* ws) noexcept {
        if (ws) {
            m_workspace_id = ws->id();
        }
        if (m_workspace != ws) {
            m_compositor.input().cursor().cancel_grab(this);
            const double open_progress = m_animation.open_progress();
            if (m_animation.is_opening()) {
                reset_open_transform();
            }
            clear_slide_clip();
            if (m_workspace) {
                if (m_animation.has_initial_position() && ws && &m_workspace->output() == &ws->output()) {
                    m_workspace->add_closing_window(this, open_progress);
                }
                m_workspace->remove(this);
            }
            snap_animation();
            m_workspace = ws;
            reparent_to_workspace();
        }
        if (ws && is_mapped()) {
            ws->promote(this);
        }
    }

    void Window::reparent_to_workspace() noexcept {
        scene::Tree* target = m_workspace ? m_workspace->tree() : m_compositor.scene().windows();
        m_scene_tree->reparent(target);
    }

    wlr_ext_foreign_toplevel_handle_v1_state Window::foreign_toplevel_state() const noexcept {
        return {
            .title = m_title.c_str(),
            .app_id = m_app_id.c_str(),
        };
    }

    void Window::update_foreign_toplevel() noexcept {
        if (!m_ext_toplevel_handle) {
            return;
        }
        const auto state = foreign_toplevel_state();
        wlr_ext_foreign_toplevel_handle_v1_update_state(m_ext_toplevel_handle, &state);
    }

    void Window::update_title(const char* title) {
        m_title = title ? title : "";
        log_debug("window title updated: '{}' [{}]", m_title, m_app_id);
        update_foreign_toplevel();
    }

    void Window::update_app_id(const char* app_id) {
        m_app_id = app_id ? app_id : "";
        log_debug("window app_id updated: '{}' [{}]", m_title, m_app_id);
        update_foreign_toplevel();
    }

    void Window::on_set_parent() {
        Window* parent = query_parent();
        const bool output_changed =
            parent && parent->output() && parent->output()->is_enabled() && parent->output() != output();
        if (output_changed) {
            set_placed(false);
            set_output(parent->output());
        }
        if (!m_floating && !m_floating_override && wants_floating()) {
            set_floating(true);
        } else if (output_changed && is_mapped()) {
            m_compositor.refocus();
        } else if (is_mapped()) {
            on_modal_changed();
        }
    }

    void Window::on_modal_changed() {
        if (!is_mapped() || !m_workspace) {
            return;
        }
        if (Window* focused = m_compositor.focused_window(); focused && focused->workspace() == m_workspace) {
            if (Window* target = m_workspace->resolve_modal(focused); target && target != focused) {
                m_workspace->promote(target);
                m_compositor.refocus();
                return;
            }
        }
        m_workspace->restack();
        if (m_workspace == &m_workspace->output().active_workspace()) {
            m_compositor.input().seat().update_idle_inhibit();
            m_compositor.update_cursor_focus();
        }
    }

}
