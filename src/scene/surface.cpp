#include "frost/scene/graph.hpp"

#include <algorithm>
#include <memory>
#include <utility>
#include <vector>

namespace frost::scene {

    namespace {

        class SurfaceAttachment final : public TreeAttachment {
        public:
            SurfaceAttachment(Tree* tree, wlr_surface* surface) : m_tree(tree), m_surface(surface) {
                m_buffer = m_tree->create_buffer(nullptr);
                m_buffer->set_surface(surface);

                m_listeners.listen(&surface->events.commit, this, &SurfaceAttachment::on_commit);
                m_listeners.listen(&surface->events.map, this, &SurfaceAttachment::on_map);
                m_listeners.listen(&surface->events.unmap, this, &SurfaceAttachment::on_unmap);
                m_listeners.listen(&surface->events.new_subsurface, this, &SurfaceAttachment::on_new_subsurface);

                m_destroy_hook.owner = this;
                m_destroy_hook.listener.notify = &SurfaceAttachment::handle_surface_destroy;
                wl_signal_add(&surface->events.destroy, &m_destroy_hook.listener);

                wlr_subsurface* sub = nullptr;
                wl_list_for_each(sub, &surface->current.subsurfaces_below, current.link) {
                    add_subsurface(sub);
                }
                wl_list_for_each(sub, &surface->current.subsurfaces_above, current.link) {
                    add_subsurface(sub);
                }

                sync_state(false);
            }

            ~SurfaceAttachment() override {
                m_destroy_hook.unlink();
                m_listeners.clear();
                m_subs.clear();
                if (m_buffer) {
                    m_buffer->clear_surface(true);
                }
            }

            SurfaceAttachment(const SurfaceAttachment&) = delete;
            SurfaceAttachment& operator=(const SurfaceAttachment&) = delete;
            SurfaceAttachment(SurfaceAttachment&&) = delete;
            SurfaceAttachment& operator=(SurfaceAttachment&&) = delete;

        private:
            struct SubEntry {
                SurfaceAttachment* owner = nullptr;
                wlr_subsurface* sub = nullptr;
                Tree* tree = nullptr;
                SignalHook destroy_hook{};

                SubEntry() = default;
                ~SubEntry() { destroy_hook.unlink(); }
                SubEntry(const SubEntry&) = delete;
                SubEntry& operator=(const SubEntry&) = delete;
                SubEntry(SubEntry&&) = delete;
                SubEntry& operator=(SubEntry&&) = delete;
            };

            static void handle_subsurface_destroy(wl_listener* listener, void* /*data*/) {
                auto* hook = wl_container_of(listener, static_cast<SignalHook*>(nullptr), listener);
                hook->unlink();
                if (auto* entry = static_cast<SubEntry*>(hook->owner); entry && entry->owner) {
                    entry->owner->remove_subsurface(entry->sub);
                }
            }

            static void handle_surface_destroy(wl_listener* listener, void* /*data*/) {
                auto* hook = wl_container_of(listener, static_cast<SignalHook*>(nullptr), listener);
                hook->unlink();
                if (auto* self = static_cast<SurfaceAttachment*>(hook->owner)) {
                    self->on_destroy();
                }
            }

            void add_subsurface(wlr_subsurface* sub) {
                if (!sub || !sub->surface) {
                    return;
                }
                if (std::ranges::any_of(m_subs, [sub](const auto& e) { return e->sub == sub; })) {
                    return;
                }
                Tree* sub_tree = create_subsurface_tree(m_tree, sub->surface);
                if (!sub_tree) {
                    return;
                }
                sub_tree->set_position(sub->current.x, sub->current.y);
                auto entry = std::make_unique<SubEntry>();
                entry->owner = this;
                entry->sub = sub;
                entry->tree = sub_tree;
                entry->destroy_hook.owner = entry.get();
                entry->destroy_hook.listener.notify = &SurfaceAttachment::handle_subsurface_destroy;
                wl_signal_add(&sub->events.destroy, &entry->destroy_hook.listener);
                m_subs.push_back(std::move(entry));
            }

            void remove_subsurface(wlr_subsurface* sub) {
                auto it = std::ranges::find_if(m_subs, [sub](const auto& e) { return e->sub == sub; });
                if (it == m_subs.end()) {
                    return;
                }
                Tree* sub_tree = (*it)->tree;
                m_subs.erase(it);
                if (sub_tree) {
                    sub_tree->destroy();
                }
            }

            void sync_state(bool use_damage) {
                if (!m_surface || !m_buffer) {
                    return;
                }

                const bool mapped = m_surface->mapped && m_surface->buffer != nullptr;
                wlr_buffer* buf = mapped ? &m_surface->buffer->base : nullptr;
                if (buf && (m_surface->current.committed & WLR_SURFACE_STATE_BUFFER) != 0) {
                    if (auto* sync_state = wlr_linux_drm_syncobj_v1_get_surface_state(m_surface)) {
                        wlr_linux_drm_syncobj_v1_state_signal_release_with_buffer(sync_state, buf);
                    }
                }

                wlr_fbox src_box{};
                wlr_surface_get_buffer_source_box(m_surface, &src_box);
                m_buffer->set_source_box(src_box);
                m_buffer->set_dest_size(m_surface->current.width, m_surface->current.height);
                m_buffer->set_transform(m_surface->current.transform);
                m_buffer->set_enabled(mapped);

                if (use_damage && buf) {
                    pixman_region32_t damage;
                    pixman_region32_init(&damage);
                    wlr_surface_get_effective_damage(m_surface, &damage);
                    m_buffer->set_buffer(buf, &damage);
                    pixman_region32_fini(&damage);
                } else {
                    m_buffer->set_buffer(buf, nullptr);
                }

                if (const auto* alpha_state = wlr_alpha_modifier_v1_get_surface_state(m_surface)) {
                    m_buffer->set_opacity(static_cast<float>(alpha_state->multiplier));
                } else {
                    m_buffer->set_opacity(1.0f);
                }

                if (const auto* rep = wlr_color_representation_v1_get_surface_state(m_surface)) {
                    if (rep->coefficients != 0) {
                        m_buffer->set_color_encoding(wlr_color_representation_v1_color_encoding_to_wlr(
                            static_cast<wp_color_representation_surface_v1_coefficients>(rep->coefficients)));
                    } else {
                        m_buffer->set_color_encoding(WLR_COLOR_ENCODING_NONE);
                    }
                    if (rep->range != 0) {
                        m_buffer->set_color_range(wlr_color_representation_v1_color_range_to_wlr(
                            static_cast<wp_color_representation_surface_v1_range>(rep->range)));
                    } else {
                        m_buffer->set_color_range(WLR_COLOR_RANGE_NONE);
                    }
                } else {
                    m_buffer->set_color_encoding(WLR_COLOR_ENCODING_NONE);
                    m_buffer->set_color_range(WLR_COLOR_RANGE_NONE);
                }

                if (const auto* img_desc = wlr_surface_get_image_description_v1_data(m_surface)) {
                    if (img_desc->tf_named != 0) {
                        m_buffer->set_transfer_function(wlr_color_manager_v1_transfer_function_to_wlr(
                            static_cast<wp_color_manager_v1_transfer_function>(img_desc->tf_named)));
                    } else {
                        m_buffer->set_transfer_function(static_cast<wlr_color_transfer_function>(0));
                    }
                    if (img_desc->primaries_named != 0) {
                        wlr_color_primaries prim{};
                        wlr_color_primaries_from_named(
                            &prim, wlr_color_manager_v1_primaries_to_wlr(
                                       static_cast<wp_color_manager_v1_primaries>(img_desc->primaries_named)));
                        m_buffer->set_primaries(prim);
                    } else {
                        m_buffer->set_primaries(std::nullopt);
                    }
                } else {
                    m_buffer->set_transfer_function(static_cast<wlr_color_transfer_function>(0));
                    m_buffer->set_primaries(std::nullopt);
                }

                auto find_tree = [this](wlr_subsurface* sub) -> Tree* {
                    auto it = std::ranges::find_if(m_subs, [sub](const auto& e) { return e->sub == sub; });
                    return it != m_subs.end() ? (*it)->tree : nullptr;
                };

                std::vector<Node*> desired;
                desired.reserve(m_subs.size() + 1);
                wlr_subsurface* sub = nullptr;
                wl_list_for_each(sub, &m_surface->current.subsurfaces_below, current.link) {
                    if (Tree* st = find_tree(sub)) {
                        st->set_position(sub->current.x, sub->current.y);
                        desired.push_back(st);
                    }
                }
                desired.push_back(m_buffer);
                wl_list_for_each(sub, &m_surface->current.subsurfaces_above, current.link) {
                    if (Tree* st = find_tree(sub)) {
                        st->set_position(sub->current.x, sub->current.y);
                        desired.push_back(st);
                    }
                }

                const auto current = m_tree->children();
                if (!std::ranges::equal(current, desired)) {
                    for (Node* n : desired) {
                        n->raise_to_top();
                    }
                }

                if (mapped && !wl_list_empty(&m_surface->current.frame_callback_list)) {
                    if (wlr_output* primary = m_buffer->primary_output(); primary && primary->enabled) {
                        wlr_output_schedule_frame(primary);
                    }
                }
            }

            void on_commit() { sync_state(true); }

            void on_map() { sync_state(false); }

            void on_unmap() {
                if (m_surface && wlr_subsurface_try_from_wlr_surface(m_surface)) {
                    sync_state(false);
                }
            }

            void on_new_subsurface(wlr_subsurface* sub) { add_subsurface(sub); }

            void on_destroy() {
                m_surface = nullptr;
                m_listeners.clear();
                m_subs.clear();
                if (m_buffer) {
                    m_buffer->clear_surface(false);
                    m_buffer->set_buffer(nullptr);
                    m_buffer->set_enabled(false);
                }
            }

            Tree* m_tree = nullptr;
            wlr_surface* m_surface = nullptr;
            Buffer* m_buffer = nullptr;
            std::vector<std::unique_ptr<SubEntry>> m_subs;
            ListenerGroup m_listeners;
            SignalHook m_destroy_hook{};
        };

        class XdgSurfaceAttachment final : public TreeAttachment {
        public:
            XdgSurfaceAttachment(Tree* outer_tree, Tree* surface_tree, wlr_xdg_surface* xdg_surface)
                : m_outer(outer_tree), m_surface_tree(surface_tree), m_xdg_surface(xdg_surface) {
                m_listeners.listen(&xdg_surface->surface->events.commit, this, &XdgSurfaceAttachment::on_commit);
                m_destroy_hook.owner = this;
                m_destroy_hook.listener.notify = &XdgSurfaceAttachment::handle_destroy;
                wl_signal_add(&xdg_surface->events.destroy, &m_destroy_hook.listener);
                sync_geometry();
            }

            ~XdgSurfaceAttachment() override {
                m_destroy_hook.unlink();
                m_listeners.clear();
            }

            XdgSurfaceAttachment(const XdgSurfaceAttachment&) = delete;
            XdgSurfaceAttachment& operator=(const XdgSurfaceAttachment&) = delete;
            XdgSurfaceAttachment(XdgSurfaceAttachment&&) = delete;
            XdgSurfaceAttachment& operator=(XdgSurfaceAttachment&&) = delete;

        private:
            static void handle_destroy(wl_listener* listener, void* /*data*/) {
                auto* hook = wl_container_of(listener, static_cast<SignalHook*>(nullptr), listener);
                hook->unlink();
                if (auto* self = static_cast<XdgSurfaceAttachment*>(hook->owner)) {
                    self->on_destroy();
                }
            }

            void sync_geometry() {
                if (!m_xdg_surface || !m_outer || !m_surface_tree) {
                    return;
                }
                if (m_xdg_surface->role == WLR_XDG_SURFACE_ROLE_POPUP && m_xdg_surface->popup) {
                    m_outer->set_position(m_xdg_surface->popup->current.geometry.x,
                                          m_xdg_surface->popup->current.geometry.y);
                }
                m_surface_tree->set_position(-m_xdg_surface->geometry.x, -m_xdg_surface->geometry.y);
            }

            void on_commit() { sync_geometry(); }

            void on_destroy() {
                m_listeners.clear();
                m_xdg_surface = nullptr;
                Tree* outer = m_outer;
                m_outer = nullptr;
                m_surface_tree = nullptr;
                if (outer) {
                    outer->destroy();
                }
            }

            Tree* m_outer = nullptr;
            Tree* m_surface_tree = nullptr;
            wlr_xdg_surface* m_xdg_surface = nullptr;
            ListenerGroup m_listeners;
            SignalHook m_destroy_hook{};
        };

        class DragIconAttachment final : public TreeAttachment {
        public:
            DragIconAttachment(Tree* outer_tree, Tree* surface_tree, wlr_drag_icon* icon)
                : m_outer(outer_tree), m_surface_tree(surface_tree), m_icon(icon) {
                m_listeners.listen(&icon->surface->events.commit, this, &DragIconAttachment::on_commit);
                m_destroy_hook.owner = this;
                m_destroy_hook.listener.notify = &DragIconAttachment::handle_destroy;
                wl_signal_add(&icon->events.destroy, &m_destroy_hook.listener);
                on_commit();
            }

            ~DragIconAttachment() override {
                m_destroy_hook.unlink();
                m_listeners.clear();
            }

            DragIconAttachment(const DragIconAttachment&) = delete;
            DragIconAttachment& operator=(const DragIconAttachment&) = delete;
            DragIconAttachment(DragIconAttachment&&) = delete;
            DragIconAttachment& operator=(DragIconAttachment&&) = delete;

        private:
            static void handle_destroy(wl_listener* listener, void* /*data*/) {
                auto* hook = wl_container_of(listener, static_cast<SignalHook*>(nullptr), listener);
                hook->unlink();
                if (auto* self = static_cast<DragIconAttachment*>(hook->owner)) {
                    self->on_destroy();
                }
            }

            void on_commit() {
                if (m_icon && m_icon->surface && m_surface_tree) {
                    m_offset_x += m_icon->surface->current.dx;
                    m_offset_y += m_icon->surface->current.dy;
                    m_surface_tree->set_position(m_offset_x, m_offset_y);
                }
            }

            void on_destroy() {
                m_listeners.clear();
                m_icon = nullptr;
                Tree* outer = m_outer;
                m_outer = nullptr;
                m_surface_tree = nullptr;
                if (outer) {
                    outer->destroy();
                }
            }

            Tree* m_outer = nullptr;
            Tree* m_surface_tree = nullptr;
            wlr_drag_icon* m_icon = nullptr;
            int m_offset_x = 0;
            int m_offset_y = 0;
            ListenerGroup m_listeners;
            SignalHook m_destroy_hook{};
        };

    }

    Tree* create_subsurface_tree(Tree* parent, wlr_surface* surface) {
        if (!parent || !surface) {
            return nullptr;
        }
        Tree* tree = parent->create_tree();
        tree->set_attachment(std::make_unique<SurfaceAttachment>(tree, surface));
        return tree;
    }

    Tree* create_xdg_surface(Tree* parent, wlr_xdg_surface* xdg_surface, Tree** surface_tree_out) {
        if (!parent || !xdg_surface || !xdg_surface->surface) {
            return nullptr;
        }
        Tree* outer = parent->create_tree();
        Tree* inner = create_subsurface_tree(outer, xdg_surface->surface);
        outer->set_attachment(std::make_unique<XdgSurfaceAttachment>(outer, inner, xdg_surface));
        if (surface_tree_out) {
            *surface_tree_out = inner;
        }
        return outer;
    }

    Tree* create_drag_icon(Tree* parent, wlr_drag_icon* drag_icon) {
        if (!parent || !drag_icon || !drag_icon->surface) {
            return nullptr;
        }
        Tree* outer = parent->create_tree();
        Tree* inner = create_subsurface_tree(outer, drag_icon->surface);
        outer->set_attachment(std::make_unique<DragIconAttachment>(outer, inner, drag_icon));
        return outer;
    }

    void LayerSurface::handle_tree_destroy(wl_listener* listener, void* /*data*/) {
        auto* hook = wl_container_of(listener, static_cast<SignalHook*>(nullptr), listener);
        hook->unlink();
        if (auto* self = static_cast<LayerSurface*>(hook->owner)) {
            self->m_tree = nullptr;
        }
    }

    LayerSurface::LayerSurface(Tree* parent, wlr_layer_surface_v1* layer_surface)
        : m_layer_surface(layer_surface), m_tree(create_subsurface_tree(parent, layer_surface->surface)) {
        if (m_tree) {
            m_tree_destroy_hook.owner = this;
            m_tree_destroy_hook.listener.notify = &LayerSurface::handle_tree_destroy;
            wl_signal_add(m_tree->destroy_signal(), &m_tree_destroy_hook.listener);
        }
    }

    LayerSurface::~LayerSurface() {
        m_tree_destroy_hook.unlink();
        if (m_tree) {
            m_tree->destroy();
            m_tree = nullptr;
        }
    }

    void LayerSurface::configure(const wlr_box& full_area, wlr_box& usable_area) noexcept {
        if (!m_layer_surface || !m_tree) {
            return;
        }

        const auto& state = m_layer_surface->current;
        const uint32_t anchor = state.anchor;
        const bool anchor_h = (anchor & (ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT | ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT)) ==
                              (ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT | ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
        const bool anchor_v = (anchor & (ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM)) ==
                              (ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM);

        const wlr_box& bounds = (state.exclusive_zone == -1) ? full_area : usable_area;

        wlr_box box{
            .x = 0,
            .y = 0,
            .width = static_cast<int>(state.desired_width),
            .height = static_cast<int>(state.desired_height),
        };

        if (anchor_h) {
            if (box.width == 0) {
                box.x = bounds.x + state.margin.left;
                box.width = std::max(0, bounds.width - state.margin.left - state.margin.right);
            } else {
                box.x = bounds.x + ((bounds.width - box.width) / 2);
            }
        } else if ((anchor & ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT) != 0) {
            box.x = bounds.x + state.margin.left;
        } else if ((anchor & ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT) != 0) {
            box.x = bounds.x + bounds.width - box.width - state.margin.right;
        } else {
            box.x = bounds.x + ((bounds.width - box.width) / 2);
        }

        if (anchor_v) {
            if (box.height == 0) {
                box.y = bounds.y + state.margin.top;
                box.height = std::max(0, bounds.height - state.margin.top - state.margin.bottom);
            } else {
                box.y = bounds.y + ((bounds.height - box.height) / 2);
            }
        } else if ((anchor & ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP) != 0) {
            box.y = bounds.y + state.margin.top;
        } else if ((anchor & ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM) != 0) {
            box.y = bounds.y + bounds.height - box.height - state.margin.bottom;
        } else {
            box.y = bounds.y + ((bounds.height - box.height) / 2);
        }

        if (state.exclusive_zone > 0 && m_layer_surface->surface && m_layer_surface->surface->mapped) {
            const wlr_edges edge = wlr_layer_surface_v1_get_exclusive_edge(m_layer_surface);
            switch (edge) {
                case WLR_EDGE_TOP: {
                    const int delta = std::clamp(state.exclusive_zone + state.margin.top, 0, usable_area.height);
                    usable_area.y += delta;
                    usable_area.height -= delta;
                    break;
                }
                case WLR_EDGE_BOTTOM: {
                    const int delta = std::clamp(state.exclusive_zone + state.margin.bottom, 0, usable_area.height);
                    usable_area.height -= delta;
                    break;
                }
                case WLR_EDGE_LEFT: {
                    const int delta = std::clamp(state.exclusive_zone + state.margin.left, 0, usable_area.width);
                    usable_area.x += delta;
                    usable_area.width -= delta;
                    break;
                }
                case WLR_EDGE_RIGHT: {
                    const int delta = std::clamp(state.exclusive_zone + state.margin.right, 0, usable_area.width);
                    usable_area.width -= delta;
                    break;
                }
                default:
                    break;
            }
        }

        m_tree->set_position(box.x, box.y);
        const auto width = static_cast<uint32_t>(std::max(0, box.width));
        const auto height = static_cast<uint32_t>(std::max(0, box.height));
        const bool needs_initial = !m_layer_surface->configured && wl_list_empty(&m_layer_surface->configure_list);
        if (needs_initial || width != m_configured_width || height != m_configured_height) {
            m_configured_width = width;
            m_configured_height = height;
            wlr_layer_surface_v1_configure(m_layer_surface, width, height);
        }
    }

}
