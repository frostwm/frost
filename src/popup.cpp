#include "frost/popup.hpp"
#include "frost/compositor.hpp"
#include "frost/input.hpp"
#include "frost/layer.hpp"
#include "frost/output.hpp"
#include "frost/util.hpp"
#include "frost/window.hpp"
#include "frost/workspace.hpp"

#include <algorithm>
#include <cstdint>
#include <optional>

namespace frost {

    namespace {

        [[nodiscard]] std::optional<wlr_box> valid_output_box(const Output* output) noexcept {
            if (!output) {
                return std::nullopt;
            }
            const wlr_box box = output->layout_box();
            if (box.width > 0 && box.height > 0) {
                return box;
            }
            return std::nullopt;
        }

        [[nodiscard]] std::optional<wlr_box> resolve_constraint_box(const Compositor& compositor, wlr_xdg_popup* popup,
                                                                    int root_lx, int root_ly) noexcept {
            wlr_surface* root_surface = root_popup_parent(popup->parent);

            if (const auto* layer = Layer::try_from(root_surface)) {
                if (auto box = valid_output_box(&layer->output())) {
                    return box;
                }
            } else if (const auto* window = Window::try_from(root_surface)) {
                const Output* parent_output = window->output();
                if (window->is_floating() && (!parent_output || !parent_output->animation().is_busy())) {
                    int parent_sx = 0;
                    int parent_sy = 0;
                    if (wlr_surface* parent_surf = wlr_surface_get_root_surface(popup->parent)) {
                        if (wlr_xdg_surface* parent_xdg = wlr_xdg_surface_try_from_wlr_surface(parent_surf);
                            parent_xdg && parent_xdg->role == WLR_XDG_SURFACE_ROLE_POPUP && parent_xdg->popup) {
                            wlr_xdg_popup_get_toplevel_coords(parent_xdg->popup, 0, 0, &parent_sx, &parent_sy);
                        }
                    }
                    const wlr_box& anchor = popup->scheduled.rules.anchor_rect;
                    const double anchor_lx =
                        static_cast<double>(root_lx) + parent_sx + anchor.x + (static_cast<double>(anchor.width) / 2.0);
                    const double anchor_ly = static_cast<double>(root_ly) + parent_sy + anchor.y +
                                             (static_cast<double>(anchor.height) / 2.0);
                    if (auto box = valid_output_box(compositor.output_at(anchor_lx, anchor_ly))) {
                        return box;
                    }
                }
                if (auto box = valid_output_box(parent_output)) {
                    return box;
                }
            } else if (auto box = valid_output_box(compositor.output_at(root_lx, root_ly))) {
                return box;
            }

            return valid_output_box(compositor.focused_output());
        }

    }

    Popup::~Popup() {
        m_listeners.clear();
        destroy_wrapper_tree();
    }

    bool Popup::is_visible_on(const wlr_box& output_box) const noexcept {
        if (output_box.width <= 0 || output_box.height <= 0) {
            return false;
        }

        scene::Tree* tree = mapped_tree();
        if (!tree) {
            return false;
        }

        int lx = 0;
        int ly = 0;
        if (!tree->coords(lx, ly)) {
            return false;
        }

        bool visible = false;
        tree->for_each_buffer([&](scene::Buffer* buffer, int sx, int sy) {
            if (visible || !buffer || !buffer->raw_buffer()) {
                return;
            }
            const int w = buffer->effective_width();
            const int h = buffer->effective_height();
            if (w <= 0 || h <= 0) {
                return;
            }
            const wlr_box buf_box{.x = sx, .y = sy, .width = w, .height = h};
            wlr_box intersection{};
            if (wlr_box_intersection(&intersection, &buf_box, &output_box)) {
                visible = true;
            }
        });

        return visible;
    }

    void Popup::destroy_wrapper_tree() noexcept {
        if (m_wrapper_tree) {
            m_wrapper_tree->destroy();
            m_wrapper_tree = nullptr;
        }
    }

    void Popup::on_destroy() {
        m_compositor.remove_popup(this);
    }

    namespace popup {

        Xdg::Xdg(Compositor& compositor, wlr_xdg_popup* xdg_popup, scene::Tree* root_tree)
            : Popup(compositor), m_xdg_popup(xdg_popup), m_root_tree(root_tree) {
            m_listeners.listen(&xdg_popup->events.destroy, this, &Xdg::on_destroy);

            scene::Tree* parent_tree = nullptr;
            wlr_surface* parent_surface = wlr_surface_get_root_surface(xdg_popup->parent);
            wlr_xdg_surface* parent_xdg = wlr_xdg_surface_try_from_wlr_surface(parent_surface);

            if (parent_xdg && parent_xdg->role == WLR_XDG_SURFACE_ROLE_POPUP && parent_xdg->data) {
                parent_tree = static_cast<scene::Tree*>(parent_xdg->data);
            } else {
                wlr_xdg_surface* root_xdg = wlr_xdg_surface_try_from_wlr_surface(root_popup_parent(xdg_popup->parent));
                scene::Tree* target_layer = (root_xdg && root_xdg->role == WLR_XDG_SURFACE_ROLE_TOPLEVEL)
                                                ? m_compositor.scene().window_popups()
                                                : m_compositor.scene().popups();
                m_wrapper_tree = target_layer->create_tree();
                m_wrapper_tree->data = m_root_tree->data;
                parent_tree = m_wrapper_tree;
            }

            xdg_popup->base->data = scene::create_xdg_surface(parent_tree, xdg_popup->base);

            m_listeners.listen(&xdg_popup->base->surface->events.commit, this, &Xdg::on_commit);
            m_listeners.listen(&xdg_popup->events.reposition, this, &Xdg::on_reposition);
            m_listeners.listen(&xdg_popup->base->surface->events.map,
                               [this](void*) { m_compositor.update_cursor_focus(); });
            m_listeners.listen(&xdg_popup->base->surface->events.unmap,
                               [this](void*) { m_compositor.update_cursor_focus(); });

            update_position();
        }

        Xdg::~Xdg() {
            if (m_xdg_popup && m_xdg_popup->base) {
                if (const auto* self_tree = static_cast<const scene::Tree*>(m_xdg_popup->base->data)) {
                    m_xdg_popup->base->data = nullptr;
                    for (const auto& popup : m_compositor.popups()) {
                        popup->invalidate_subtree(self_tree);
                    }
                }
            }
        }

        wlr_surface* Xdg::surface() const noexcept {
            return (m_xdg_popup && m_xdg_popup->base) ? m_xdg_popup->base->surface : nullptr;
        }

        scene::Tree* Xdg::mapped_tree() const noexcept {
            wlr_surface* surf = surface();
            if (!surf || !surf->mapped) {
                return nullptr;
            }
            return static_cast<scene::Tree*>(m_xdg_popup->base->data);
        }

        void Xdg::update_position() noexcept {
            if (!m_wrapper_tree || !m_root_tree) {
                return;
            }
            int root_lx = 0;
            int root_ly = 0;
            const bool visible = m_root_tree->coords(root_lx, root_ly);
            m_wrapper_tree->set_position(root_lx, root_ly);
            m_wrapper_tree->set_enabled(visible);
        }

        bool Xdg::dismiss_if_matching(const scene::Tree* root, const scene::Tree* except_root) {
            if (!m_xdg_popup) {
                return false;
            }
            if (except_root && m_root_tree == except_root) {
                return false;
            }
            if (root && m_root_tree != root) {
                return false;
            }
            wlr_xdg_popup_destroy(m_xdg_popup);
            return true;
        }

        void Xdg::invalidate_subtree(const scene::Tree* ancestor) noexcept {
            if (!m_xdg_popup || !m_xdg_popup->base) {
                return;
            }
            for (const auto* tree = static_cast<const scene::Tree*>(m_xdg_popup->base->data); tree;
                 tree = tree->parent()) {
                if (tree == ancestor) {
                    m_xdg_popup->base->data = nullptr;
                    break;
                }
            }
        }

        void Xdg::unconstrain() {
            update_position();

            int root_lx = 0;
            int root_ly = 0;
            static_cast<void>(m_root_tree->coords(root_lx, root_ly));

            if (const auto output_box = resolve_constraint_box(m_compositor, m_xdg_popup, root_lx, root_ly)) {
                const wlr_box toplevel_space_box{
                    .x = output_box->x - root_lx,
                    .y = output_box->y - root_ly,
                    .width = output_box->width,
                    .height = output_box->height,
                };
                wlr_xdg_popup_unconstrain_from_box(m_xdg_popup, &toplevel_space_box);
                return;
            }

            wlr_xdg_surface_schedule_configure(m_xdg_popup->base);
        }

        void Xdg::on_commit() {
            if (m_xdg_popup->base->initial_commit) {
                unconstrain();
            }
        }

        void Xdg::on_reposition() {
            unconstrain();
        }

        XWayland::XWayland(Compositor& compositor, wlr_xwayland_surface* xsurface)
            : Popup(compositor), m_surface(xsurface) {
            m_listeners.listen(&xsurface->events.associate, this, &XWayland::on_associate);
            m_listeners.listen(&xsurface->events.dissociate, this, &XWayland::on_dissociate);
            m_listeners.listen(&xsurface->events.destroy, this, &XWayland::on_destroy);
            m_listeners.listen(&xsurface->events.request_configure, this, &XWayland::on_request_configure);
            m_listeners.listen(&xsurface->events.set_geometry, this, &XWayland::update_position);
            m_listeners.listen(&xsurface->events.set_override_redirect, this, &XWayland::on_set_override_redirect);

            if (xsurface->surface) {
                on_associate();
            }
        }

        wlr_surface* XWayland::surface() const noexcept {
            return m_surface ? m_surface->surface : nullptr;
        }

        bool XWayland::wants_focus() const noexcept {
            return m_surface && m_surface->override_redirect &&
                   wlr_xwayland_surface_override_redirect_wants_focus(m_surface);
        }

        void XWayland::set_activated(bool activated) noexcept {
            if (m_surface) {
                wlr_xwayland_surface_activate(m_surface, activated);
            }
        }

        scene::Tree* XWayland::mapped_tree() const noexcept {
            wlr_surface* surf = surface();
            if (!surf || !surf->mapped) {
                return nullptr;
            }
            return m_wrapper_tree;
        }

        void XWayland::update_position() noexcept {
            if (!m_wrapper_tree || !m_surface) {
                return;
            }
            Workspace* ws = m_workspace;
            if (const auto* parent = Window::try_from(m_surface->parent); parent && parent->workspace()) {
                ws = parent->workspace();
            }
            const bool visible = !ws || (ws->output().is_enabled() && ws == &ws->output().active_workspace() &&
                                         !ws->output().animation().is_busy());
            m_wrapper_tree->set_position(m_surface->x, m_surface->y);
            m_wrapper_tree->set_enabled(visible);
        }

        void XWayland::on_associate() {
            m_surface_listeners.clear();
            if (m_surface && m_surface->surface) {
                m_surface_listeners.listen(&m_surface->surface->events.map, this, &XWayland::on_map);
                m_surface_listeners.listen(&m_surface->surface->events.unmap, this, &XWayland::on_unmap);
                if (m_surface->surface->mapped) {
                    on_map();
                }
            }
        }

        void XWayland::on_dissociate() {
            set_workspace(nullptr);
            m_surface_listeners.clear();
            destroy_wrapper_tree();
        }

        void XWayland::on_map() {
            Workspace* ws = nullptr;
            if (const auto* parent = Window::try_from(m_surface->parent); parent && parent->workspace()) {
                ws = parent->workspace();
            } else if (m_surface->pid > 0) {
                if (const Window* focused = m_compositor.focused_window();
                    focused && focused->xwayland_surface() && focused->xwayland_surface()->pid == m_surface->pid) {
                    ws = focused->workspace();
                }
            }
            if (!ws) {
                Output* out = m_compositor.output_at(m_surface->x, m_surface->y);
                if (!out) {
                    out = m_compositor.focused_output();
                }
                if (out) {
                    ws = &out->active_workspace();
                }
            }
            set_workspace(ws);

            destroy_wrapper_tree();
            m_wrapper_tree = m_compositor.scene().window_popups()->create_tree();
            if (m_wrapper_tree) {
                scene::create_subsurface_tree(m_wrapper_tree, m_surface->surface);
                update_position();
            }
            if (m_wrapper_tree && m_wrapper_tree->enabled() && wants_focus() && !m_compositor.is_locked()) {
                set_activated(true);
                m_compositor.focus_surface(m_surface->surface);
            }
            m_compositor.update_cursor_focus();
        }

        void XWayland::on_unmap() {
            set_workspace(nullptr);
            destroy_wrapper_tree();
            if (m_surface->surface && m_compositor.input().seat().focused_surface() == m_surface->surface) {
                m_compositor.refocus();
                return;
            }
            m_compositor.update_cursor_focus();
        }

        void XWayland::on_request_configure(wlr_xwayland_surface_configure_event* event) {
            wlr_xwayland_surface_configure(m_surface, event->x, event->y, std::max<uint16_t>(1, event->width),
                                           std::max<uint16_t>(1, event->height));
            if (m_wrapper_tree && m_surface->surface && m_surface->surface->mapped) {
                m_wrapper_tree->set_position(event->x, event->y);
            }
        }

        void XWayland::on_set_override_redirect() {
            if (m_surface && !m_surface->override_redirect) {
                m_compositor.recreate_as_window(this);
            }
        }

        void XWayland::set_workspace(Workspace* workspace) {
            m_workspace_listeners.clear();
            m_workspace = workspace;
            if (m_workspace && m_workspace->tree()) {
                m_workspace_listeners.listen(m_workspace->tree()->destroy_signal(), this,
                                             &XWayland::on_workspace_destroy);
            }
        }

        void XWayland::on_workspace_destroy() {
            m_workspace = nullptr;
            m_workspace_listeners.clear();
        }

    }

}
