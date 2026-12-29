#include "frost/input/cursor.hpp"
#include "frost/compositor.hpp"
#include "frost/input.hpp"
#include "frost/input/grab.hpp"
#include "frost/layer.hpp"
#include "frost/output.hpp"
#include "frost/popup.hpp"
#include "frost/util.hpp"
#include "frost/window.hpp"
#include "frost/workspace.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace frost::input {

    namespace {

        [[nodiscard]] Layer* matching_exclusive_layer(wlr_surface* surface, const Layer* excl) noexcept {
            auto* layer = Layer::try_from(root_popup_parent(surface));
            if (layer && layer->is_mapped() && layer->is_exclusive() && layer->layer() == excl->layer()) {
                return layer;
            }
            return nullptr;
        }

        [[nodiscard]] bool is_outgoing_window(const Window* window) noexcept {
            if (!window) {
                return false;
            }
            const Workspace* ws = window->workspace();
            return ws && ws != &ws->output().active_workspace();
        }

    }

    Cursor::Cursor(Input& input)
        : m_input(input), m_wlr_cursor(wlr_cursor_create()),
          m_pointer_gestures(wlr_pointer_gestures_v1_create(m_input.compositor().display())),
          m_relative_pointer_mgr(wlr_relative_pointer_manager_v1_create(m_input.compositor().display())) {
        if (const char* env_theme = std::getenv("XCURSOR_THEME"); env_theme && *env_theme != '\0') {
            m_env_xcursor_theme = env_theme;
        }
        wlr_cursor_attach_output_layout(m_wlr_cursor, m_input.compositor().output_layout());
        apply_config(m_input.compositor().config().cursor());

        m_listeners.listen(&m_wlr_cursor->events.motion, this, &Cursor::on_motion);
        m_listeners.listen(&m_wlr_cursor->events.motion_absolute, this, &Cursor::on_motion_absolute);
        m_listeners.listen(&m_wlr_cursor->events.button, this, &Cursor::on_button);
        m_listeners.listen(&m_wlr_cursor->events.axis, this, &Cursor::on_axis);
        m_listeners.listen(&m_wlr_cursor->events.frame, this, &Cursor::on_frame);
        m_listeners.listen(&m_wlr_cursor->events.swipe_begin, this, &Cursor::on_swipe_begin);
        m_listeners.listen(&m_wlr_cursor->events.swipe_update, this, &Cursor::on_swipe_update);
        m_listeners.listen(&m_wlr_cursor->events.swipe_end, this, &Cursor::on_swipe_end);
        m_listeners.listen(&m_wlr_cursor->events.pinch_begin, [this](void* d) {
            auto* ev = static_cast<wlr_pointer_pinch_begin_event*>(d);
            m_input.seat().notify_activity();
            if (m_input.compositor().handle_modal_axis_or_gesture()) {
                m_suppress_pinch = true;
                return;
            }
            m_suppress_pinch = false;
            wlr_pointer_gestures_v1_send_pinch_begin(m_pointer_gestures, m_input.seat().raw(), ev->time_msec,
                                                     ev->fingers);
        });
        m_listeners.listen(&m_wlr_cursor->events.pinch_update, [this](void* d) {
            auto* ev = static_cast<wlr_pointer_pinch_update_event*>(d);
            m_input.seat().notify_activity();
            if (m_suppress_pinch) {
                return;
            }
            wlr_pointer_gestures_v1_send_pinch_update(m_pointer_gestures, m_input.seat().raw(), ev->time_msec, ev->dx,
                                                      ev->dy, ev->scale, ev->rotation);
        });
        m_listeners.listen(&m_wlr_cursor->events.pinch_end, [this](void* d) {
            auto* ev = static_cast<wlr_pointer_pinch_end_event*>(d);
            m_input.seat().notify_activity();
            if (m_suppress_pinch) {
                m_suppress_pinch = false;
                return;
            }
            wlr_pointer_gestures_v1_send_pinch_end(m_pointer_gestures, m_input.seat().raw(), ev->time_msec,
                                                   ev->cancelled);
        });
        m_listeners.listen(&m_wlr_cursor->events.hold_begin, [this](void* d) {
            auto* ev = static_cast<wlr_pointer_hold_begin_event*>(d);
            m_input.seat().notify_activity();
            wlr_pointer_gestures_v1_send_hold_begin(m_pointer_gestures, m_input.seat().raw(), ev->time_msec,
                                                    ev->fingers);
        });
        m_listeners.listen(&m_wlr_cursor->events.hold_end, [this](void* d) {
            auto* ev = static_cast<wlr_pointer_hold_end_event*>(d);
            m_input.seat().notify_activity();
            wlr_pointer_gestures_v1_send_hold_end(m_pointer_gestures, m_input.seat().raw(), ev->time_msec,
                                                  ev->cancelled);
        });
    }

    Cursor::~Cursor() {
        m_listeners.clear();
        if (m_cursor_mgr) {
            wlr_xcursor_manager_destroy(m_cursor_mgr);
        }
        if (m_wlr_cursor) {
            wlr_cursor_destroy(m_wlr_cursor);
        }
    }

    void Cursor::apply_config(const CursorConfig& config) {
        if (m_cursor_mgr && m_config == config) {
            return;
        }
        m_config = config;

        const char* theme = effective_theme();
        if (m_cursor_mgr) {
            wlr_xcursor_manager_destroy(m_cursor_mgr);
        }
        m_cursor_mgr = wlr_xcursor_manager_create(theme, config.size);
        wlr_xcursor_manager_load(m_cursor_mgr, 1);

        if (m_current_shape) {
            set_xcursor(m_current_shape);
        } else if (!m_input.seat().focused_pointer_surface()) {
            restore_default_cursor();
        }
        if (auto* xwayland = m_input.compositor().xwayland()) {
            set_xwayland_cursor(xwayland);
        }
    }

    void Cursor::restore_default_cursor() noexcept {
        set_xcursor(m_grab ? m_grab->cursor_name() : m_input.compositor().modal_cursor_shape());
    }

    void Cursor::set_xwayland_cursor(wlr_xwayland* xwayland) {
        if (!xwayland || !m_cursor_mgr) {
            return;
        }
        wlr_xcursor* xcursor = wlr_xcursor_manager_get_xcursor(m_cursor_mgr, "default", 1);
        if (xcursor && xcursor->image_count > 0) {
            wlr_xcursor_image* image = xcursor->images[0];
            wlr_buffer* buffer = wlr_xcursor_image_get_buffer(image);
            wlr_xwayland_set_cursor(xwayland, buffer, static_cast<int32_t>(image->hotspot_x),
                                    static_cast<int32_t>(image->hotspot_y));
        }
    }

    Window* Cursor::grabbed_window() const noexcept {
        return m_grab ? m_grab->window() : nullptr;
    }

    bool Cursor::is_tiled_resizing(const Workspace* ws) const noexcept {
        return m_grab && m_grab->resized_workspace() == ws;
    }

    void Cursor::clear_grab() noexcept {
        m_grab.reset();
    }

    void Cursor::forget_device(const wlr_input_device* device) {
        m_last_abs_pos.erase(device);
        if (device && m_swipe_device == device) {
            if (m_swipe_state == SwipeState::Workspace) {
                m_input.compositor().cancel_workspace_swipe();
            }
            m_swipe_state = SwipeState::Idle;
            m_swipe_device = nullptr;
        }
    }

    bool Cursor::resolve_button_grab(int* ox, int* oy) const noexcept {
        if (!m_button_grab || m_input.seat().pointer_button_count() == 0 || m_input.seat().is_drag_active()) {
            return false;
        }
        wlr_surface* surface = m_input.seat().focused_pointer_surface();
        if (!surface || !surface->mapped) {
            return false;
        }
        const Compositor& comp = m_input.compositor();
        if (comp.has_pointer_modal()) {
            return false;
        }
        wlr_surface* root = root_popup_parent(surface);
        if (comp.is_session_locked()) {
            const Output* lock_out = comp.output_from_lock_surface(root);
            if (!lock_out || !lock_out->is_enabled()) {
                return false;
            }
        } else {
            if (const auto* excl = comp.exclusive_layer(); excl && !matching_exclusive_layer(surface, excl)) {
                return false;
            }
            if (const Window* win = Window::try_from(root)) {
                const Workspace* ws = win->workspace();
                if (!ws || !ws->output().is_enabled() || ws != &ws->output().active_workspace() ||
                    comp.is_workspace_swiping()) {
                    return false;
                }
            } else if (const Layer* layer = Layer::try_from(root)) {
                if (!layer->output().is_enabled()) {
                    return false;
                }
            }
        }
        int x = 0;
        int y = 0;
        if (!comp.scene().surface_coords(surface, x, y)) {
            return false;
        }
        if (ox) {
            *ox = x;
        }
        if (oy) {
            *oy = y;
        }
        return true;
    }

    void Cursor::start_grab(Window* window, uint32_t button) {
        if (m_grab) {
            end_grab(false);
        }

        const int ws_x = window->workspace() ? window->workspace()->slide_offset_x() : 0;
        if (button == btn_right) {
            if (window->is_tiled() && window->workspace()) {
                auto session = window->workspace()->begin_tiled_resize(window, m_wlr_cursor->x - ws_x, m_wlr_cursor->y);
                if (!session) {
                    return;
                }
                m_grab = std::make_unique<TiledResizeGrab>(window, button, m_wlr_cursor->x, m_wlr_cursor->y,
                                                           std::move(session));
            } else if (window->is_floating()) {
                const wlr_box box = window->geometry_box();
                const double rel_x = (m_wlr_cursor->x - ws_x) - box.x;
                const double rel_y = m_wlr_cursor->y - box.y;
                uint32_t edges = WLR_EDGE_NONE;

                if (rel_x < box.width / 3.0) {
                    edges |= WLR_EDGE_LEFT;
                } else if (rel_x > box.width * (2.0 / 3.0)) {
                    edges |= WLR_EDGE_RIGHT;
                }

                if (rel_y < box.height / 3.0) {
                    edges |= WLR_EDGE_TOP;
                } else if (rel_y > box.height * (2.0 / 3.0)) {
                    edges |= WLR_EDGE_BOTTOM;
                }

                if (edges == WLR_EDGE_NONE) {
                    const uint32_t horiz = (rel_x < (box.width / 2.0)) ? WLR_EDGE_LEFT : WLR_EDGE_RIGHT;
                    const uint32_t vert = (rel_y < (box.height / 2.0)) ? WLR_EDGE_TOP : WLR_EDGE_BOTTOM;
                    edges = horiz | vert;
                }

                m_grab = std::make_unique<ResizeGrab>(window, button, m_wlr_cursor->x, m_wlr_cursor->y, edges);
            }
        } else if (window->is_tiled() && window->workspace()) {
            m_grab = std::make_unique<TiledMoveGrab>(window, button, m_wlr_cursor->x, m_wlr_cursor->y);
        } else if (window->is_floating()) {
            m_grab = std::make_unique<MoveGrab>(window, button, m_wlr_cursor->x, m_wlr_cursor->y);
        }

        if (!m_grab) {
            return;
        }

        m_input.seat().clear_pointer_focus();
        restore_default_cursor();
        m_grab->start();
    }

    void Cursor::consume_button(uint32_t button) {
        if (!std::ranges::contains(m_consumed_buttons, button)) {
            m_consumed_buttons.push_back(button);
        }
    }

    void Cursor::end_grab(bool commit) {
        if (!m_grab) {
            return;
        }
        auto grab = std::move(m_grab);
        if (!commit) {
            consume_button(grab->button());
        }
        grab->end(commit);
        restore_default_cursor();
        update_focus();
    }

    void Cursor::cancel_grab(const Window* window) {
        if (m_grab && (!window || m_grab->involves_window(window))) {
            end_grab(false);
        }
    }

    bool Cursor::refresh_grab(const Output* output) {
        if (!m_grab || !output) {
            return false;
        }
        const Window* win = m_grab->window();
        if (!win || win->output() != output) {
            return false;
        }
        if (!m_grab->is_valid()) {
            end_grab(false);
            return false;
        }
        m_grab->on_motion(m_wlr_cursor->x, m_wlr_cursor->y);
        return true;
    }

    void Cursor::toggle_grab_floating() {
        if (!m_grab) {
            return;
        }
        Window* window = m_grab->window();
        if (!window || !window->is_mapped() || window->is_fullscreen()) {
            return;
        }
        Workspace* ws = window->workspace();
        if (!ws) {
            return;
        }

        const wlr_box cur = window->geometry_box();

        if (window->is_tiled()) {
            m_grab.reset();
            window->set_floating_in_grab(true, cur);
            ws->restack();
            ws->arrange();
            m_grab = std::make_unique<MoveGrab>(window, btn_left, m_wlr_cursor->x, m_wlr_cursor->y);
            m_grab->start();
        } else if (window->is_floating()) {
            m_grab.reset();
            window->set_floating_in_grab(false, cur);
            ws->restack();
            m_grab = std::make_unique<TiledMoveGrab>(window, btn_left, m_wlr_cursor->x, m_wlr_cursor->y);
            m_grab->start();
            ws->arrange();
            ws->swap_tiled_at(window, m_wlr_cursor->x - ws->slide_offset_x(), m_wlr_cursor->y);
        }
    }

    void Cursor::handle_motion(wlr_input_device* device, uint32_t time_msec, const Motion& motion) {
        m_input.seat().notify_activity();
        if (motion.rel_dx != 0.0 || motion.rel_dy != 0.0 || motion.unaccel_dx != 0.0 || motion.unaccel_dy != 0.0) {
            wlr_relative_pointer_manager_v1_send_relative_motion(m_relative_pointer_mgr, m_input.seat().raw(),
                                                                 static_cast<uint64_t>(time_msec) * 1000, motion.rel_dx,
                                                                 motion.rel_dy, motion.unaccel_dx, motion.unaccel_dy);
        }
        double dx = motion.dx;
        double dy = motion.dy;
        if (m_input.constraints().apply(dx, dy)) {
            const double prev_x = m_wlr_cursor->x;
            const double prev_y = m_wlr_cursor->y;
            wlr_output* prev_out = wlr_output_layout_output_at(m_input.compositor().output_layout(), prev_x, prev_y);
            wlr_cursor_move(m_wlr_cursor, device, dx, dy);
            const bool moved = m_wlr_cursor->x != prev_x || m_wlr_cursor->y != prev_y;
            wlr_output* next_out =
                wlr_output_layout_output_at(m_input.compositor().output_layout(), m_wlr_cursor->x, m_wlr_cursor->y);
            if (next_out != prev_out && !m_grab && !m_button_grab && !m_input.compositor().focused_window() &&
                !m_input.compositor().is_locked()) {
                m_input.compositor().set_focused_output(nullptr);
            }
            process_motion(time_msec, moved);
        }
    }

    void Cursor::on_motion(wlr_pointer_motion_event* event) {
        if (!m_last_abs_pos.empty()) {
            m_last_abs_pos.erase(&event->pointer->base);
        }
        handle_motion(&event->pointer->base, event->time_msec,
                      {
                          .dx = event->delta_x,
                          .dy = event->delta_y,
                          .rel_dx = event->delta_x,
                          .rel_dy = event->delta_y,
                          .unaccel_dx = event->unaccel_dx,
                          .unaccel_dy = event->unaccel_dy,
                      });
    }

    void Cursor::on_motion_absolute(wlr_pointer_motion_absolute_event* event) {
        auto* device = &event->pointer->base;
        double lx = 0.0;
        double ly = 0.0;
        wlr_cursor_absolute_to_layout_coords(m_wlr_cursor, device, event->x, event->y, &lx, &ly);
        if (!std::isfinite(lx) || !std::isfinite(ly)) {
            m_input.seat().notify_activity();
            return;
        }

        const double move_dx = lx - m_wlr_cursor->x;
        const double move_dy = ly - m_wlr_cursor->y;
        double rel_dx = move_dx;
        double rel_dy = move_dy;

        if (const auto [it, inserted] = m_last_abs_pos.try_emplace(device, Point{.x = lx, .y = ly}); !inserted) {
            rel_dx = lx - it->second.x;
            rel_dy = ly - it->second.y;
            it->second = {.x = lx, .y = ly};
        } else if (m_input.constraints().is_locked()) {
            rel_dx = 0.0;
            rel_dy = 0.0;
        }

        handle_motion(device, event->time_msec,
                      {
                          .dx = move_dx,
                          .dy = move_dy,
                          .rel_dx = rel_dx,
                          .rel_dy = rel_dy,
                          .unaccel_dx = rel_dx,
                          .unaccel_dy = rel_dy,
                      });
    }

    void Cursor::on_button(wlr_pointer_button_event* event) {
        if (event->state == WL_POINTER_BUTTON_STATE_RELEASED && std::erase(m_consumed_buttons, event->button) > 0) {
            m_input.seat().notify_activity();
            return;
        }

        if (m_input.compositor().has_pointer_modal()) {
            if (event->state == WL_POINTER_BUTTON_STATE_PRESSED) {
                m_input.seat().notify_activity();
                consume_button(event->button);
                m_input.compositor().handle_modal_button(event->button, m_wlr_cursor->x, m_wlr_cursor->y);
            } else if (m_input.seat().pointer_button_count() > 0) {
                m_input.seat().notify_button(event->time_msec, event->button, event->state);
            } else {
                m_input.seat().notify_activity();
            }
            return;
        }

        if (event->state == WL_POINTER_BUTTON_STATE_PRESSED) {
            std::erase(m_consumed_buttons, event->button);
        }

        if (m_grab) {
            m_input.seat().notify_activity();
            if (event->state == WL_POINTER_BUTTON_STATE_RELEASED && event->button == m_grab->button()) {
                end_grab();
                return;
            }
            if (event->state == WL_POINTER_BUTTON_STATE_PRESSED) {
                if (event->button != m_grab->button()) {
                    consume_button(event->button);
                }
                if (event->button == btn_right && m_grab->button() == btn_left) {
                    toggle_grab_floating();
                }
            }
            return;
        }

        if (m_input.compositor().is_workspace_swiping()) {
            m_input.seat().notify_activity();
            if (event->state == WL_POINTER_BUTTON_STATE_PRESSED) {
                consume_button(event->button);
            }
            return;
        }

        if (m_input.seat().is_drag_active()) {
            m_input.seat().notify_button(event->time_msec, event->button, event->state);
            return;
        }

        if (m_button_grab) {
            const bool valid = resolve_button_grab();
            if (valid || event->state == WL_POINTER_BUTTON_STATE_RELEASED) {
                m_input.seat().notify_button(event->time_msec, event->button, event->state);
                if (!valid || m_input.seat().pointer_button_count() == 0) {
                    clear_button_grab();
                    update_focus();
                }
                return;
            }
            clear_button_grab();
            update_focus();
        }

        if (m_input.compositor().is_session_locked()) {
            if (event->state == WL_POINTER_BUTTON_STATE_PRESSED) {
                double sx = 0.0;
                double sy = 0.0;
                if (wlr_surface* surface =
                        m_input.compositor().scene().surface_at(m_wlr_cursor->x, m_wlr_cursor->y, &sx, &sy)) {
                    if (auto* out = m_input.compositor().output_from_lock_surface(surface)) {
                        m_input.compositor().set_focused_output(out);
                        if (wlr_surface* lock_surf = m_input.compositor().lock_surface_for(out)) {
                            m_input.compositor().focus_surface(lock_surf);
                        }
                    }
                }
            }
        } else if (event->state == WL_POINTER_BUTTON_STATE_PRESSED) {
            double sx = 0.0;
            double sy = 0.0;
            wlr_surface* surface = nullptr;
            Window* window =
                m_input.compositor().scene().window_at(m_wlr_cursor->x, m_wlr_cursor->y, &surface, &sx, &sy);
            const auto* excl = m_input.compositor().exclusive_layer();
            if (excl) {
                if (const auto* layer = matching_exclusive_layer(surface, excl)) {
                    m_input.compositor().set_focused_output(&layer->output());
                    m_input.compositor().focus_surface(layer->surface());
                }
            } else if (is_outgoing_window(window ? window : Window::try_from(root_popup_parent(surface)))) {
                m_input.seat().notify_activity();
                consume_button(event->button);
                return;
            } else {
                if (window != nullptr) {
                    m_input.compositor().focus_window(window, false);

                    wlr_keyboard* keyboard = m_input.seat().keyboard();
                    const uint32_t mods = keyboard ? (wlr_keyboard_get_modifiers(keyboard) & key_modifier_mask) : 0;
                    const bool can_tiled_resize = event->button == btn_right && window->is_tiled() &&
                                                  window->workspace() && window->workspace()->can_tiled_resize();
                    const bool can_tiled_move = event->button == btn_left && window->is_tiled() && window->workspace();
                    if (mods == m_input.compositor().mod_key() && window == m_input.compositor().focused_window() &&
                        (event->button == btn_left || event->button == btn_right) &&
                        (window->is_floating() || can_tiled_resize || can_tiled_move)) {
                        m_input.seat().notify_activity();
                        start_grab(window, event->button);
                        return;
                    }
                } else if (surface != nullptr) {
                    auto* layer = Layer::try_from(root_popup_parent(surface));
                    if (layer && layer->is_focusable()) {
                        m_input.compositor().set_focused_output(&layer->output());
                        m_input.compositor().focus_surface(layer->surface());
                    } else if (layer && layer->layer() == ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND) {
                        m_input.compositor().set_focused_output(nullptr);
                        m_input.compositor().focus_window(m_input.compositor().focused_window(), false);
                    } else if (auto* popup = m_input.compositor().find_popup(wlr_surface_get_root_surface(surface));
                               popup && popup->wants_focus()) {
                        m_input.compositor().set_focused_output(
                            m_input.compositor().output_at(m_wlr_cursor->x, m_wlr_cursor->y));
                        popup->set_activated(true);
                        m_input.compositor().focus_surface(popup->surface());
                    } else {
                        m_input.compositor().focus_window(m_input.compositor().focused_window(), false);
                    }
                } else {
                    m_input.compositor().set_focused_output(nullptr);
                    m_input.compositor().focus_window(nullptr, false);
                }
            }
        }
        m_input.seat().notify_button(event->time_msec, event->button, event->state);
        if (event->state == WL_POINTER_BUTTON_STATE_PRESSED && m_input.seat().pointer_button_count() > 0 &&
            m_input.seat().focused_pointer_surface() && !m_input.seat().is_drag_active()) {
            m_button_grab = true;
        }
    }

    void Cursor::on_axis(wlr_pointer_axis_event* event) {
        if (m_input.compositor().handle_modal_axis_or_gesture()) {
            m_input.seat().notify_activity();
            return;
        }
        m_input.seat().notify_axis(event->time_msec, event->orientation, event->delta, event->delta_discrete,
                                   event->source, event->relative_direction);
    }

    void Cursor::on_frame() {
        m_input.seat().notify_frame();
    }

    void Cursor::on_swipe_begin(wlr_pointer_swipe_begin_event* event) {
        m_input.seat().notify_activity();
        if (m_swipe_state == SwipeState::Workspace && !m_input.compositor().is_workspace_swiping()) {
            m_swipe_state = SwipeState::Idle;
            m_swipe_device = nullptr;
        }
        if (m_input.compositor().handle_modal_axis_or_gesture()) {
            m_swipe_state = SwipeState::Suppressed;
            m_swipe_device = event->pointer ? &event->pointer->base : nullptr;
            return;
        }
        if (m_swipe_state == SwipeState::Suppressed) {
            m_swipe_state = SwipeState::Idle;
            m_swipe_device = nullptr;
        }
        if (m_swipe_state == SwipeState::Workspace) {
            return;
        }
        if (m_button_grab && !resolve_button_grab()) {
            clear_button_grab();
        }
        if (event->fingers == 3 && !m_grab && !m_button_grab && !m_input.seat().is_drag_active() &&
            m_input.compositor().begin_workspace_swipe()) {
            m_swipe_state = SwipeState::Workspace;
            m_swipe_device = event->pointer ? &event->pointer->base : nullptr;
            m_input.seat().clear_pointer_focus();
            return;
        }
        wlr_pointer_gestures_v1_send_swipe_begin(m_pointer_gestures, m_input.seat().raw(), event->time_msec,
                                                 event->fingers);
    }

    void Cursor::on_swipe_update(wlr_pointer_swipe_update_event* event) {
        m_input.seat().notify_activity();
        if (m_swipe_state == SwipeState::Suppressed) {
            return;
        }
        if (m_swipe_state == SwipeState::Workspace) {
            m_input.compositor().update_workspace_swipe(event->dx);
            return;
        }
        wlr_pointer_gestures_v1_send_swipe_update(m_pointer_gestures, m_input.seat().raw(), event->time_msec, event->dx,
                                                  event->dy);
    }

    void Cursor::on_swipe_end(wlr_pointer_swipe_end_event* event) {
        m_input.seat().notify_activity();
        if (m_swipe_state == SwipeState::Suppressed) {
            m_swipe_state = SwipeState::Idle;
            m_swipe_device = nullptr;
            return;
        }
        if (m_swipe_state == SwipeState::Workspace) {
            m_swipe_state = SwipeState::Idle;
            m_swipe_device = nullptr;
            m_input.compositor().end_workspace_swipe();
            return;
        }
        wlr_pointer_gestures_v1_send_swipe_end(m_pointer_gestures, m_input.seat().raw(), event->time_msec,
                                               event->cancelled);
    }

    void Cursor::process_motion(uint32_t time_msec, bool from_motion) {
        m_input.seat().update_drag_icons_position();

        if (m_grab) {
            m_grab->on_motion(m_wlr_cursor->x, m_wlr_cursor->y);
            return;
        }

        if (m_input.compositor().is_workspace_swiping()) {
            return;
        }

        if (m_input.compositor().has_pointer_modal()) {
            m_input.seat().clear_pointer_focus();
            return;
        }

        if (m_input.constraints().is_locked() && !m_input.compositor().is_locked()) {
            return;
        }

        if (m_button_grab) {
            int ox = 0;
            int oy = 0;
            if (resolve_button_grab(&ox, &oy)) {
                m_input.seat().notify_motion(time_msec, m_wlr_cursor->x - ox, m_wlr_cursor->y - oy);
                return;
            }
            clear_button_grab();
        }

        double sx = 0.0;
        double sy = 0.0;
        wlr_surface* surface = m_input.compositor().scene().surface_at(m_wlr_cursor->x, m_wlr_cursor->y, &sx, &sy);
        if (surface) {
            Compositor& comp = m_input.compositor();
            if (!comp.is_session_locked()) {
                if (const auto* excl = comp.exclusive_layer(); excl && !matching_exclusive_layer(surface, excl)) {
                    m_input.seat().clear_pointer_focus();
                    return;
                }
                if (is_outgoing_window(Window::try_from(root_popup_parent(surface)))) {
                    m_input.seat().clear_pointer_focus();
                    return;
                }
            }
            if (from_motion && comp.config().focus_follows_mouse() && !comp.is_locked() &&
                !m_input.seat().is_drag_active()) {
                if (Window* win = Window::try_from(surface)) {
                    const Workspace* ws = win->workspace();
                    if (ws && ws->output().is_enabled() && !ws->output().animation().is_active()) {
                        if (Window* target = ws->resolve_modal(win);
                            target != comp.focused_window() || !target->is_activated()) {
                            comp.focus_window(win, false);
                            return;
                        }
                    }
                }
            }
            m_input.seat().notify_enter(surface, sx, sy);
            m_input.seat().notify_motion(time_msec, sx, sy);
        } else {
            m_input.seat().clear_pointer_focus();
        }
    }

    void Cursor::update_focus() {
        if (m_input.compositor().is_workspace_swiping()) {
            return;
        }

        if (m_grab) {
            if (!m_grab->is_valid()) {
                end_grab(false);
            }
            return;
        }

        const wlr_seat_pointer_state& ptr = m_input.seat().raw()->pointer_state;
        const wlr_surface* prev_surface = ptr.focused_surface;
        const double prev_sx = ptr.sx;
        const double prev_sy = ptr.sy;

        process_motion(now_msec());

        if (ptr.focused_surface && (ptr.focused_surface != prev_surface || ptr.sx != prev_sx || ptr.sy != prev_sy)) {
            m_input.seat().notify_frame();
        }
    }

}
