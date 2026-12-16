#include "frost/layer.hpp"
#include "frost/compositor.hpp"
#include "frost/log.hpp"
#include "frost/output.hpp"

#include <utility>

namespace frost {

    Layer::Layer(Output& output, wlr_layer_surface_v1* layer_surface)
        : m_output(output), m_layer_surface(layer_surface) {
        scene::Tree* parent = m_output.compositor().scene().layer_tree(layer_surface->pending.layer);
        m_scene_layer = std::make_unique<scene::LayerSurface>(parent, layer_surface);
        m_scene_tree = m_scene_layer->tree();
        layer_surface->data = this;

        m_listeners.listen(&layer_surface->surface->events.commit, this, &Layer::on_commit);
        m_listeners.listen(&layer_surface->surface->events.map, this, &Layer::on_map);
        m_listeners.listen(&layer_surface->surface->events.unmap, this, &Layer::on_unmap);
        m_listeners.listen(&layer_surface->events.destroy, this, &Layer::on_destroy);
        m_listeners.listen(&layer_surface->events.new_popup, this, &Layer::on_new_popup);
    }

    Layer::~Layer() {
        m_listeners.clear();
        if (m_layer_surface) {
            m_layer_surface->data = nullptr;
        }
        if (scene::Tree* live_tree = m_scene_layer ? m_scene_layer->tree() : nullptr) {
            live_tree->set_enabled(false);
        }
        if (scene::Tree* tree = std::exchange(m_scene_tree, nullptr)) {
            m_output.compositor().dismiss_popups(tree);
        }
        m_scene_layer.reset();
    }

    void Layer::on_commit() {
        if ((m_layer_surface->current.committed & WLR_LAYER_SURFACE_V1_STATE_LAYER) && m_scene_tree) {
            scene::Tree* new_parent = m_output.compositor().scene().layer_tree(layer());
            m_scene_tree->reparent(new_parent);
        }

        constexpr uint32_t arrange_mask = WLR_LAYER_SURFACE_V1_STATE_DESIRED_SIZE | WLR_LAYER_SURFACE_V1_STATE_ANCHOR |
                                          WLR_LAYER_SURFACE_V1_STATE_EXCLUSIVE_ZONE |
                                          WLR_LAYER_SURFACE_V1_STATE_MARGIN |
                                          WLR_LAYER_SURFACE_V1_STATE_EXCLUSIVE_EDGE | WLR_LAYER_SURFACE_V1_STATE_LAYER;

        if (m_layer_surface->initial_commit || (m_layer_surface->current.committed & arrange_mask)) {
            m_output.arrange_layers();
        }

        if (m_layer_surface->current.committed &
            (WLR_LAYER_SURFACE_V1_STATE_KEYBOARD_INTERACTIVITY | WLR_LAYER_SURFACE_V1_STATE_LAYER)) {
            m_output.compositor().refocus();
        }
    }

    void Layer::on_map() {
        log_debug("layer surface mapped: namespace '{}'",
                  m_layer_surface->_namespace ? m_layer_surface->_namespace : "");

        m_output.arrange_layers();
        m_output.compositor().on_layer_mapped(*this);
    }

    void Layer::on_unmap() {
        if (m_layer_surface) {
            log_debug("layer surface unmapped: namespace '{}'",
                      m_layer_surface->_namespace ? m_layer_surface->_namespace : "");
        }
        m_output.compositor().dismiss_popups(m_scene_tree);
        m_output.arrange_layers();
        m_output.compositor().refocus();
    }

    void Layer::on_destroy() {
        m_output.remove_layer(this);
    }

    void Layer::on_new_popup(wlr_xdg_popup* popup) {
        m_output.compositor().create_popup(popup);
    }

}
