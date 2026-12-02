#pragma once

#include "frost/listener.hpp"
#include "frost/scene/graph.hpp"
#include "frost/wlroots.hpp"

#include <memory>

namespace frost {

    class Output;

    class Layer {
    public:
        Layer(Output& output, wlr_layer_surface_v1* layer_surface);
        ~Layer();

        Layer(const Layer&) = delete;
        Layer& operator=(const Layer&) = delete;

        [[nodiscard]] wlr_layer_surface_v1* raw() const noexcept { return m_layer_surface; }
        [[nodiscard]] wlr_surface* surface() const noexcept { return m_layer_surface->surface; }
        [[nodiscard]] scene::LayerSurface* scene_layer() const noexcept { return m_scene_layer.get(); }
        [[nodiscard]] scene::Tree* scene_tree() const noexcept { return m_scene_tree; }
        [[nodiscard]] Output* output() const noexcept { return &m_output; }
        [[nodiscard]] bool is_mapped() const noexcept { return surface()->mapped; }
        [[nodiscard]] bool is_initialized() const noexcept { return m_layer_surface->initialized; }
        [[nodiscard]] bool is_exclusive() const noexcept {
            const auto cur_layer = m_layer_surface->current.layer;
            return (cur_layer == ZWLR_LAYER_SHELL_V1_LAYER_TOP || cur_layer == ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY) &&
                   m_layer_surface->current.keyboard_interactive ==
                       ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE;
        }
        [[nodiscard]] bool is_focusable() const noexcept {
            return m_layer_surface->current.keyboard_interactive != ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE;
        }
        [[nodiscard]] static Layer* try_from(wlr_surface* surface) noexcept {
            if (!surface) {
                return nullptr;
            }
            auto* raw = wlr_layer_surface_v1_try_from_wlr_surface(surface);
            return raw ? static_cast<Layer*>(raw->data) : nullptr;
        }
        [[nodiscard]] zwlr_layer_shell_v1_layer layer() const noexcept { return m_layer_surface->current.layer; }
        [[nodiscard]] int32_t exclusive_zone() const noexcept { return m_layer_surface->current.exclusive_zone; }

    private:
        void on_commit();
        void on_map();
        void on_unmap();
        void on_destroy();
        void on_new_popup(wlr_xdg_popup* popup);

        Output& m_output;
        wlr_layer_surface_v1* m_layer_surface = nullptr;
        std::unique_ptr<scene::LayerSurface> m_scene_layer;
        scene::Tree* m_scene_tree = nullptr;

        ListenerGroup m_listeners;
    };

}
