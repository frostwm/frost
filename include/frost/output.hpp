#pragma once

#include "frost/animation.hpp"
#include "frost/config.hpp"
#include "frost/listener.hpp"
#include "frost/wlroots.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace frost {

    class Compositor;
    class Workspace;
    class Layer;
    enum class Direction : uint8_t;

    class Output {
    public:
        Output(Compositor& compositor, wlr_output* wlr_output);
        ~Output();

        Output(const Output&) = delete;
        Output& operator=(const Output&) = delete;

        [[nodiscard]] Compositor& compositor() const noexcept { return m_compositor; }
        [[nodiscard]] wlr_output* raw() const noexcept { return m_wlr_output; }
        [[nodiscard]] const wlr_box& usable_area() const noexcept { return m_usable_area; }

        [[nodiscard]] bool matches(const wlr_output* wlr_out) const noexcept { return m_wlr_output == wlr_out; }
        [[nodiscard]] bool is_enabled() const noexcept { return m_wlr_output->enabled; }
        [[nodiscard]] bool is_config_disabled() const noexcept { return m_state == State::Disabled; }
        [[nodiscard]] bool set_dpms(bool on, const OutputConfig* cfg);
        [[nodiscard]] const OutputConfig* runtime_override() const noexcept {
            return m_runtime_override ? &*m_runtime_override : nullptr;
        }
        void apply_runtime_override(OutputConfig cfg);
        void sync_file_config(const OutputConfig* cfg);
        [[nodiscard]] scene::SceneOutput* scene_output() const noexcept { return m_scene_output.get(); }
        bool apply_config(const OutputConfig* cfg, bool initial = false);
        [[nodiscard]] bool is_nested() const noexcept;
        [[nodiscard]] wlr_box layout_box() const noexcept;
        [[nodiscard]] bool layout_box_changed() const noexcept;
        [[nodiscard]] Output* adjacent_output(Direction direction) const noexcept;

        [[nodiscard]] Workspace& active_workspace() const noexcept { return *m_active_workspace; }
        void set_active_workspace(Workspace* ws) noexcept { m_active_workspace = ws; }
        [[nodiscard]] Workspace& workspace(uint32_t id);
        [[nodiscard]] std::span<const std::unique_ptr<Workspace>> workspaces() const noexcept { return m_workspaces; }
        [[nodiscard]] WorkspaceAnimation& animation() noexcept { return m_animation; }
        [[nodiscard]] const WorkspaceAnimation& animation() const noexcept { return m_animation; }

        void add_layer(wlr_layer_surface_v1* layer_surface);
        void remove_layer(Layer* layer);
        void destroy_layers();
        void arrange_layers(bool force_arrange_workspaces = false);
        [[nodiscard]] std::span<const std::unique_ptr<Layer>> layers() const noexcept { return m_layers; }

    private:
        enum class State : uint8_t {
            Enabled,
            DpmsOff,
            Disabled,
        };

        void sync_workspace_protocol();
        void on_frame();
        void on_request_state(const wlr_output_event_request_state* event);
        void on_destroy();

        Compositor& m_compositor;
        wlr_output* m_wlr_output = nullptr;
        std::unique_ptr<scene::SceneOutput> m_scene_output;
        wlr_box m_layout_box{};
        wlr_box m_usable_area{};
        wlr_ext_workspace_group_handle_v1* m_workspace_group = nullptr;
        std::vector<std::unique_ptr<Workspace>> m_workspaces;
        std::vector<std::unique_ptr<Layer>> m_layers;
        Workspace* m_active_workspace = nullptr;
        WorkspaceAnimation m_animation;
        State m_state = State::Enabled;
        std::optional<OutputConfig> m_file_config;
        std::optional<OutputConfig> m_runtime_override;

        ListenerGroup m_listeners;
    };

}
