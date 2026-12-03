#include "frost/scene.hpp"
#include "frost/layer.hpp"
#include "frost/output.hpp"
#include "frost/window.hpp"

namespace frost {

    void Border::init(scene::Tree* parent) noexcept {
        static constexpr std::array<float, 4> transparent{0.0f, 0.0f, 0.0f, 0.0f};
        m_rect = parent->create_rect(0, 0, transparent);
        m_rect->set_enabled(false);
    }

    void Border::update(int w, int h, int bw, const std::array<float, 4>& color, float opacity, float corner_radius,
                        float corner_power, const wlr_box* clip) noexcept {
        if (!m_rect || bw <= 0 || w <= 0 || h <= 0 || (color[3] * opacity) <= 0.0f) {
            hide();
            return;
        }
        const std::array<float, 4> c{
            color[0] * opacity,
            color[1] * opacity,
            color[2] * opacity,
            color[3] * opacity,
        };

        const wlr_box outer{.x = -bw, .y = -bw, .width = w + (2 * bw), .height = h + (2 * bw)};
        std::optional<wlr_box> local_clip;
        if (clip) {
            wlr_box vis{};
            if (!wlr_box_intersection(&vis, &outer, clip)) {
                hide();
                return;
            }
            local_clip = wlr_box{
                .x = vis.x + bw,
                .y = vis.y + bw,
                .width = vis.width,
                .height = vis.height,
            };
        }

        m_rect->set_position(outer.x, outer.y);
        m_rect->set_size(outer.width, outer.height);
        m_rect->set_border(bw, corner_radius, corner_power);
        m_rect->set_clip(local_clip);
        m_rect->set_color(c);
        m_rect->raise_to_top();
        m_rect->set_enabled(true);
    }

    void Border::hide() noexcept {
        if (m_rect) {
            m_rect->set_enabled(false);
        }
    }

    Scene::Scene(wl_display* display, wlr_output_layout* output_layout, bool supports_output_color_transform)
        : m_output_layout(output_layout), m_root(std::make_unique<scene::Tree>(this, nullptr)) {
        m_scene_background = m_root->create_tree();
        m_scene_bottom = m_root->create_tree();
        m_scene_windows = m_root->create_tree();
        m_scene_top = m_root->create_tree();
        m_scene_fullscreen = m_root->create_tree();
        m_scene_window_popups = m_root->create_tree();
        m_scene_overlay = m_root->create_tree();
        m_scene_popups = m_root->create_tree();
        m_scene_drag_icons = m_root->create_tree();
        m_scene_lock = m_root->create_tree();
        m_scene_lock_background = m_scene_lock->create_tree();
        m_scene_lock_surfaces = m_scene_lock->create_tree();
        m_scene_lock->set_enabled(false);
        m_scene_ui = m_root->create_tree();

        if (m_output_layout) {
            m_listeners.listen(&m_output_layout->events.change, this, &Scene::on_layout_change);
        }

        if (auto* gamma_mgr = wlr_gamma_control_manager_v1_create(display)) {
            if (supports_output_color_transform) {
                gamma_mgr->fallback_gamma_size = 256;
            }
            m_listeners.listen(&gamma_mgr->events.set_gamma, [this](void* data) {
                on_set_gamma(static_cast<const wlr_gamma_control_manager_v1_set_gamma_event*>(data));
            });
        }
    }

    Scene::~Scene() {
        m_listeners.clear();
        m_outputs.clear();
        m_root.reset();
    }

    scene::Tree* Scene::layer_tree(zwlr_layer_shell_v1_layer layer) const noexcept {
        switch (layer) {
            case ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND:
                return m_scene_background;
            case ZWLR_LAYER_SHELL_V1_LAYER_BOTTOM:
                return m_scene_bottom;
            case ZWLR_LAYER_SHELL_V1_LAYER_TOP:
                return m_scene_top;
            case ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY:
                return m_scene_overlay;
        }
        return m_scene_top;
    }

    std::unique_ptr<scene::SceneOutput> Scene::create_output(wlr_output* output) {
        if (!output) {
            return nullptr;
        }
        auto scene_out = std::make_unique<scene::SceneOutput>(*this, output);
        m_outputs.push_back(scene_out.get());
        return scene_out;
    }

    void Scene::unregister_output(scene::SceneOutput* output) noexcept {
        std::erase(m_outputs, output);
    }

    void Scene::add_to_output_layout(wlr_output_layout_output* layout_output,
                                     scene::SceneOutput* scene_output) noexcept {
        if (layout_output && scene_output) {
            scene_output->set_layout_output(layout_output);
        }
    }

    void Scene::damage_box(const wlr_box& box) noexcept {
        for (scene::SceneOutput* out : m_outputs) {
            out->damage_layout_box(box);
        }
    }

    void Scene::damage_all_outputs() noexcept {
        for (scene::SceneOutput* out : m_outputs) {
            out->damage_whole();
        }
    }

    void Scene::on_set_gamma(const wlr_gamma_control_manager_v1_set_gamma_event* event) {
        if (!event || !event->output) {
            return;
        }
        for (scene::SceneOutput* out : m_outputs) {
            if (out->raw() == event->output) {
                out->set_gamma_control(event->control);
                return;
            }
        }
    }

    void Scene::on_layout_change() {
        damage_all_outputs();
    }

    void Scene::set_session_lock_active(bool active) {
        m_scene_lock->set_enabled(active);
    }

    void Scene::update_lock_background(std::span<const std::unique_ptr<Output>> outputs) {
        m_scene_lock_background->destroy_children();
        static constexpr std::array<float, 4> black{0.0f, 0.0f, 0.0f, 1.0f};
        for (const auto& out : outputs) {
            if (!out->is_enabled()) {
                continue;
            }
            const wlr_box box = out->layout_box();
            if (box.width <= 0 || box.height <= 0) {
                continue;
            }
            auto* rect = m_scene_lock_background->create_rect(box.width, box.height, black);
            rect->set_position(box.x, box.y);
        }
    }

    scene::Node* Scene::interactive_node_at(double lx, double ly, double* sx, double* sy) const {
        if (m_scene_lock->enabled()) {
            return m_scene_lock->node_at(lx, ly, sx, sy);
        }

        const auto children = m_root->children();
        for (auto it = children.rbegin(); it != children.rend(); ++it) {
            scene::Node* child = *it;
            if (!child->enabled() || child == m_scene_drag_icons || child == m_scene_ui || child == m_scene_lock) {
                continue;
            }
            if (child->type() == scene::NodeType::Tree) {
                if (scene::Node* hit = static_cast<const scene::Tree*>(child)->node_at(
                        lx, ly, sx, sy, /*ignore_untagged_rects=*/true)) {
                    return hit;
                }
            }
        }
        return nullptr;
    }

    wlr_surface* Scene::surface_at(double lx, double ly, double* sx, double* sy) const {
        scene::Node* node = interactive_node_at(lx, ly, sx, sy);
        if (!node || node->type() != scene::NodeType::Buffer) {
            return nullptr;
        }
        return static_cast<scene::Buffer*>(node)->surface();
    }

    Window* Scene::window_at(double lx, double ly, wlr_surface** surface, double* sx, double* sy) const {
        if (surface) {
            *surface = nullptr;
        }
        scene::Node* node = interactive_node_at(lx, ly, sx, sy);
        if (!node) {
            return nullptr;
        }
        if (node->type() == scene::NodeType::Buffer) {
            wlr_surface* surf = static_cast<scene::Buffer*>(node)->surface();
            if (!surf) {
                return nullptr;
            }
            if (surface) {
                *surface = surf;
            }
        } else if (node->type() != scene::NodeType::Rect) {
            return nullptr;
        }

        scene::Tree* tree = node->parent();
        while (tree && !tree->data) {
            tree = tree->parent();
        }

        auto* window = tree ? static_cast<Window*>(tree->data) : nullptr;
        if (window && surface && !*surface) {
            *surface = window->surface();
        }
        return window;
    }

    bool Scene::surface_coords(wlr_surface* surface, int& lx, int& ly) const noexcept {
        if (!surface || !m_root) {
            return false;
        }

        bool found = false;
        int out_x = 0;
        int out_y = 0;

        auto search_tree = [&](scene::Tree* tree) {
            if (!tree || found) {
                return;
            }
            int tx = 0;
            int ty = 0;
            if (!tree->coords(tx, ty)) {
                return;
            }
            tree->for_each_buffer([&](scene::Buffer* buffer, int bx, int by) {
                if (!found && buffer->raw_buffer() && buffer->surface() == surface) {
                    out_x = bx;
                    out_y = by;
                    found = true;
                }
            });
        };

        if (m_scene_lock && m_scene_lock->enabled()) {
            search_tree(m_scene_lock_surfaces);
        } else if (const auto* win = Window::try_from(surface)) {
            search_tree(win->scene_tree());
        } else if (const auto* layer = Layer::try_from(wlr_surface_get_root_surface(surface))) {
            search_tree(layer->scene_tree());
        } else {
            search_tree(m_scene_window_popups);
            search_tree(m_scene_popups);
        }

        if (!found) {
            return false;
        }
        lx = out_x;
        ly = out_y;
        return true;
    }

}
