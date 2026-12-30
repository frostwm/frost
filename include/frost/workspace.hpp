#pragma once

#include "frost/animation.hpp"
#include "frost/layout.hpp"
#include "frost/wlroots.hpp"

#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace frost {

    class Scene;
    class Window;
    class Output;

    class Workspace {
    public:
        Workspace(uint32_t id, Output& output, Scene& scene, wlr_ext_workspace_group_handle_v1* group);
        ~Workspace();

        Workspace(const Workspace&) = delete;
        Workspace& operator=(const Workspace&) = delete;

        [[nodiscard]] uint32_t id() const noexcept { return m_id; }
        [[nodiscard]] Output& output() const noexcept { return m_output; }
        [[nodiscard]] scene::Tree* tree() const noexcept { return m_tree; }
        [[nodiscard]] int slide_offset_x() const noexcept { return (m_tree && m_tree->enabled()) ? m_tree->x() : 0; }
        [[nodiscard]] std::span<Window* const> focus_stack() const noexcept { return m_focus_stack; }
        [[nodiscard]] std::span<Window* const> windows() const noexcept { return m_windows; }
        [[nodiscard]] Window* focused_window() const noexcept {
            return m_focus_stack.empty() ? nullptr : m_focus_stack.front();
        }

        void activate() noexcept;
        void deactivate() noexcept;
        void set_protocol_group(wlr_ext_workspace_group_handle_v1* group, bool active = false);
        void prepare_slide() noexcept;
        void apply_slide_clip(int offset_x) noexcept;
        void clear_slide_clips() noexcept;
        void snap_animations() noexcept;

        void promote(Window* window);
        void remove(Window* window) noexcept;
        [[nodiscard]] bool is_urgent() const noexcept;
        void update_urgency() noexcept;
        Window* cycle();
        [[nodiscard]] Window* resolve_modal(Window* window) const noexcept;

        void arrange();
        void restack(bool update_popups = true);
        void swap_tiled_at(Window* window, double cursor_x, double cursor_y);
        [[nodiscard]] bool swap_window_in_direction(Direction direction);
        [[nodiscard]] Window* window_in_direction(Direction direction) const;
        [[nodiscard]] wlr_box next_tile_box() const;
        [[nodiscard]] bool is_solitary() const noexcept;
        [[nodiscard]] bool is_occluded_tiled(const Window* window) const noexcept;
        [[nodiscard]] size_t tiled_count() const noexcept;

        [[nodiscard]] bool has_closing_animations() const noexcept { return !m_closing_windows.empty(); }
        void add_closing_window(Window* window, double initial_progress = 1.0);
        bool step_closing_animations(TimePoint now) noexcept;
        void snap_closing_animations() noexcept;

        [[nodiscard]] bool is_resizing() const noexcept;
        [[nodiscard]] bool can_tiled_resize() const noexcept;
        [[nodiscard]] std::unique_ptr<layout::ResizeSession> begin_tiled_resize(Window* window, double cursor_x,
                                                                                double cursor_y);
        [[nodiscard]] layout::Context layout_context() const;

    private:
        [[nodiscard]] const LayoutConfig& layout_config() const noexcept;
        void swap_windows(Window* a, Window* b);
        void sync_layout();

        uint32_t m_id = 1;
        Output& m_output;
        scene::Tree* m_tree = nullptr;
        wlr_ext_workspace_handle_v1* m_handle = nullptr;
        Window* m_active_fullscreen = nullptr;
        std::vector<Window*> m_focus_stack;
        std::vector<Window*> m_windows;
        std::vector<std::unique_ptr<ClosingWindow>> m_closing_windows;
        std::unique_ptr<layout::Base> m_layout;
    };

}
