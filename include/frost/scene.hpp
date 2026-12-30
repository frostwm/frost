#pragma once

#include "frost/listener.hpp"
#include "frost/scene/graph.hpp"
#include "frost/wlroots.hpp"

#include <array>
#include <memory>
#include <span>
#include <vector>

namespace frost {

    class Output;
    class Window;

    class Border {
    public:
        void init(scene::Tree* parent) noexcept;
        void update(int w, int h, int bw, const std::array<float, 4>& color, float opacity = 1.0f,
                    float corner_radius = 0.0f, float corner_power = 2.0f, const wlr_box* clip = nullptr) noexcept;
        void hide() noexcept;
        [[nodiscard]] bool is_enabled() const noexcept { return m_node && m_node->enabled(); }

    private:
        scene::Border* m_node = nullptr;
    };

    class Shadow {
    public:
        static constexpr int default_softness = 28;
        static constexpr int default_offset_x = 0;
        static constexpr int default_offset_y = 6;
        static constexpr float active_alpha = 0.50f;
        static constexpr float inactive_alpha = 0.30f;

        void init(scene::Tree* parent) noexcept;
        void update(int w, int h, int bw, float opacity, bool active, float corner_radius = 0.0f,
                    float corner_power = 2.0f, const wlr_box* clip = nullptr, double scale = 1.0) noexcept;
        void hide() noexcept;
        [[nodiscard]] bool is_enabled() const noexcept { return m_node && m_node->enabled(); }

    private:
        scene::Shadow* m_node = nullptr;
    };

    class Scene {
    public:
        Scene(wl_display* display, wlr_output_layout* output_layout, bool supports_output_color_transform = true);
        ~Scene();

        Scene(const Scene&) = delete;
        Scene& operator=(const Scene&) = delete;

        void set_linux_dmabuf_v1(wlr_linux_dmabuf_v1* dmabuf) noexcept { m_dmabuf = dmabuf; }
        void set_color_manager_v1(wlr_color_manager_v1* color_manager) noexcept { m_color_manager = color_manager; }
        [[nodiscard]] wlr_linux_dmabuf_v1* linux_dmabuf() const noexcept { return m_dmabuf; }
        [[nodiscard]] wlr_color_manager_v1* color_manager() const noexcept { return m_color_manager; }

        [[nodiscard]] scene::Tree* root() const noexcept { return m_root.get(); }
        [[nodiscard]] scene::Tree* windows() const noexcept { return m_scene_windows; }
        [[nodiscard]] scene::Tree* fullscreen() const noexcept { return m_scene_fullscreen; }
        [[nodiscard]] scene::Tree* popups() const noexcept { return m_scene_popups; }
        [[nodiscard]] scene::Tree* window_popups() const noexcept { return m_scene_window_popups; }
        [[nodiscard]] scene::Tree* drag_icons() const noexcept { return m_scene_drag_icons; }
        [[nodiscard]] scene::Tree* lock_surfaces() const noexcept { return m_scene_lock_surfaces; }
        [[nodiscard]] scene::Tree* ui() const noexcept { return m_scene_ui; }
        [[nodiscard]] scene::Tree* layer_tree(zwlr_layer_shell_v1_layer layer) const noexcept;

        void set_session_lock_active(bool active);
        void update_lock_background(std::span<const std::unique_ptr<Output>> outputs);

        [[nodiscard]] std::unique_ptr<scene::SceneOutput> create_output(wlr_output* output);
        void unregister_output(scene::SceneOutput* output) noexcept;
        void add_to_output_layout(wlr_output_layout_output* layout_output, scene::SceneOutput* scene_output) noexcept;
        void damage_box(const wlr_box& box) noexcept;
        void damage_all_outputs() noexcept;
        [[nodiscard]] uint64_t generation() const noexcept { return m_generation; }
        void bump_generation() noexcept { ++m_generation; }

        [[nodiscard]] wlr_surface* surface_at(double lx, double ly, double* sx, double* sy) const;
        [[nodiscard]] Window* window_at(double lx, double ly, wlr_surface** surface, double* sx, double* sy) const;
        [[nodiscard]] bool surface_coords(wlr_surface* surface, int& lx, int& ly) const noexcept;

    private:
        [[nodiscard]] scene::Node* interactive_node_at(double lx, double ly, double* sx, double* sy) const;
        void on_set_gamma(const wlr_gamma_control_manager_v1_set_gamma_event* event);
        void on_layout_change();

        wlr_output_layout* m_output_layout = nullptr;
        wlr_linux_dmabuf_v1* m_dmabuf = nullptr;
        wlr_color_manager_v1* m_color_manager = nullptr;

        std::unique_ptr<scene::Tree> m_root;
        scene::Tree* m_scene_background = nullptr;
        scene::Tree* m_scene_bottom = nullptr;
        scene::Tree* m_scene_windows = nullptr;
        scene::Tree* m_scene_top = nullptr;
        scene::Tree* m_scene_fullscreen = nullptr;
        scene::Tree* m_scene_window_popups = nullptr;
        scene::Tree* m_scene_overlay = nullptr;
        scene::Tree* m_scene_popups = nullptr;
        scene::Tree* m_scene_drag_icons = nullptr;
        scene::Tree* m_scene_lock = nullptr;
        scene::Tree* m_scene_lock_background = nullptr;
        scene::Tree* m_scene_lock_surfaces = nullptr;
        scene::Tree* m_scene_ui = nullptr;

        std::vector<scene::SceneOutput*> m_outputs;
        uint64_t m_generation = 0;
        ListenerGroup m_listeners;
    };

}
