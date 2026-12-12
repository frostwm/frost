#pragma once

#include "frost/animation.hpp"
#include "frost/config.hpp"
#include "frost/listener.hpp"
#include "frost/lock.hpp"
#include "frost/output/manager.hpp"
#include "frost/scene.hpp"
#include "frost/wlroots.hpp"

#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <sys/types.h>
#include <vector>

namespace frost {

    namespace ipc {
        class Server;
    }

    namespace popup {
        class XWayland;
    }

    namespace window {
        class XWayland;
    }

    namespace ui {
        class AnimatedOverlay;
        class ConfigNotification;
        class ExitDialog;
    }

    class Output;
    class Window;
    class Popup;
    class Layer;
    class Input;
    class Bell;

    struct KeybindResult {
        bool handled = false;
        bool repeat = false;
    };

    struct CancelInteractions {
        bool animations = false;
        bool window_pick = true;
        bool exit_dialog = true;
        scene::Tree* except_popup_root = nullptr;
    };

    class Compositor {
    public:
        Compositor();
        ~Compositor();

        Compositor(const Compositor&) = delete;
        Compositor& operator=(const Compositor&) = delete;

        bool init(std::optional<std::filesystem::path> config_path = std::nullopt);
        void run();
        void quit() noexcept;

        // Core accessors
        [[nodiscard]] wl_display* display() const noexcept { return m_display; }
        [[nodiscard]] wlr_backend* backend() const noexcept { return m_backend; }
        [[nodiscard]] wlr_renderer* renderer() const noexcept { return m_renderer; }
        [[nodiscard]] wlr_allocator* allocator() const noexcept { return m_allocator; }
        [[nodiscard]] const Config& config() const noexcept { return *m_config; }
        [[nodiscard]] bool has_input() const noexcept { return m_input != nullptr; }
        [[nodiscard]] Input& input() noexcept { return *m_input; }
        [[nodiscard]] const Input& input() const noexcept { return *m_input; }
        [[nodiscard]] wlr_xwayland* xwayland() const noexcept { return m_xwayland; }
        [[nodiscard]] Scene& scene() noexcept { return *m_scene; }
        [[nodiscard]] const Scene& scene() const noexcept { return *m_scene; }
        [[nodiscard]] wlr_output_layout* output_layout() const noexcept {
            return m_output_manager ? m_output_manager->layout() : nullptr;
        }
        [[nodiscard]] Output* output_from_wlr(wlr_output* wlr_out) const noexcept {
            return m_output_manager ? m_output_manager->from_wlr(wlr_out) : nullptr;
        }
        [[nodiscard]] Output* output_at(double lx, double ly) const noexcept {
            return m_output_manager ? m_output_manager->at(lx, ly) : nullptr;
        }
        [[nodiscard]] Output* focused_output() const noexcept {
            return m_output_manager ? m_output_manager->focused() : nullptr;
        }
        void set_focused_output(Output* output) noexcept {
            if (m_output_manager) {
                m_output_manager->set_focused(output);
            }
        }
        [[nodiscard]] std::span<const std::unique_ptr<Output>> outputs() const noexcept {
            return m_output_manager ? m_output_manager->outputs() : std::span<const std::unique_ptr<Output>>{};
        }
        [[nodiscard]] Layer* exclusive_layer() const noexcept;
        [[nodiscard]] bool is_session_locked() const noexcept { return m_lock && m_lock->is_locked(); }
        [[nodiscard]] bool is_exit_dialog_open() const noexcept;
        [[nodiscard]] bool has_visible_overlay() const noexcept;
        [[nodiscard]] bool is_locked() const noexcept {
            return is_session_locked() || is_exit_dialog_open() || exclusive_layer() != nullptr;
        }
        bool show_exit_dialog();
        void hide_exit_dialog(bool immediate = false);
        void show_config_error();
        void hide_config_error(bool immediate = false);
        bool sync_overlays();
        bool step_overlays(TimePoint now) noexcept;
        [[nodiscard]] bool is_picking_window() const noexcept { return static_cast<bool>(m_window_picker); }
        bool start_window_pick(std::move_only_function<void(const Window*)> callback);
        void finish_window_pick(const Window* window);
        void cancel_window_pick() { finish_window_pick(nullptr); }
        [[nodiscard]] bool has_pointer_modal() const noexcept { return is_picking_window() || is_exit_dialog_open(); }
        [[nodiscard]] const char* modal_cursor_shape() const noexcept {
            return is_picking_window() ? "crosshair" : "default";
        }
        [[nodiscard]] bool handle_modal_key(uint32_t modifiers, std::span<const xkb_keysym_t> syms);
        void handle_modal_button(uint32_t button, double lx, double ly);
        [[nodiscard]] bool handle_modal_axis_or_gesture();
        void cancel_interactions(const CancelInteractions& options = {});
        [[nodiscard]] Output* output_from_lock_surface(wlr_surface* surface) const noexcept {
            return m_lock ? m_lock->output_from_surface(surface) : nullptr;
        }
        [[nodiscard]] wlr_surface* lock_surface_for(const Output* output) const noexcept {
            return m_lock ? m_lock->surface_for_output(output) : nullptr;
        }
        void sync_session_lock() {
            if (m_lock) {
                m_lock->sync();
            }
        }
        void remove_lock_surface(const Output* output) noexcept {
            if (m_lock) {
                m_lock->remove_output(output);
            }
        }
        void on_session_locked(bool already_locked);
        void on_session_unlocked();
        [[nodiscard]] bool allows_tearing(const Output* output) const noexcept;
        [[nodiscard]] wlr_ext_foreign_toplevel_list_v1* foreign_toplevel_list() const noexcept {
            return m_foreign_toplevel_list;
        }
        [[nodiscard]] wlr_ext_workspace_manager_v1* workspace_manager() const noexcept { return m_workspace_manager; }
        [[nodiscard]] Window* focused_window() const noexcept;
        [[nodiscard]] std::span<const std::unique_ptr<Window>> windows() const noexcept { return m_windows; }
        [[nodiscard]] uint64_t next_window_id() noexcept { return m_next_window_id++; }
        [[nodiscard]] std::span<const std::unique_ptr<Popup>> popups() const noexcept { return m_popups; }
        [[nodiscard]] Popup* find_popup(const wlr_surface* surface) const noexcept;
        [[nodiscard]] bool is_workspace_swiping() const noexcept { return m_swipe_output != nullptr; }
        [[nodiscard]] uint32_t mod_key() const noexcept { return m_mod_key; }

        // Window management & interactions
        KeybindResult handle_keybinding(uint32_t modifiers, xkb_keysym_t sym, bool is_repeat = false);
        void focus_window(Window* window, bool allow_warp = true);
        void focus_window_in_direction(Direction direction);
        void swap_window_in_direction(Direction direction);
        void focus_workspace(uint32_t id) { focus_workspace(focused_output(), id); }
        void focus_workspace(Output* output, uint32_t id);
        void move_to_workspace(Window* window, uint32_t id);
        bool begin_workspace_swipe();
        void update_workspace_swipe(double dx);
        void end_workspace_swipe();
        void cancel_workspace_swipe();
        bool cancel_swipe_for(Output* output);
        void cancel_animations();
        void focus_surface(wlr_surface* surface);
        void refocus();
        void on_layer_mapped(Layer& layer);
        void focus_layer(Layer* layer);
        void dismiss_popups(scene::Tree* root = nullptr, scene::Tree* except_root = nullptr);
        void update_popup_positions(scene::Tree* root = nullptr) noexcept;
        void update_cursor_focus() noexcept;

        // Collection management
        void map_window(Window* window);
        void unmap_window(Window* window);
        void create_window(wlr_xwayland_surface* xsurface);
        void remove_window(Window* window);
        void create_popup(wlr_xdg_popup* popup);
        void create_popup(wlr_xwayland_surface* xsurface);
        void remove_popup(Popup* popup);
        void recreate_as_popup(window::XWayland* window);
        void recreate_as_window(popup::XWayland* popup);
        void remove_output(Output* output) {
            if (m_output_manager) {
                m_output_manager->remove(output);
            }
        }
        void on_output_enabled_changed(Output* output) {
            if (m_output_manager) {
                m_output_manager->on_enabled_changed(output);
            }
        }
        void on_output_state_changed(Output* output) {
            if (m_output_manager) {
                m_output_manager->on_state_changed(output);
            }
        }
        void on_animation_finished();

    private:
        void restack_windows();
        bool warp_cursor_to(const wlr_box& box) noexcept;
        void warp_to_empty_output(const Workspace* ws) noexcept;

        void on_new_window(wlr_xdg_toplevel* toplevel);
        void on_new_layer(wlr_layer_surface_v1* layer_surface);
        void on_request_activate(wlr_xdg_activation_v1_request_activate_event* event);
        void on_workspace_commit(wlr_ext_workspace_v1_commit_event* event);
        void execute_action(const Action& action);
        void spawn(const action::Spawn& action);
        [[nodiscard]] std::array<ui::AnimatedOverlay*, 2> overlays() const noexcept;
        bool try_switch_vt(xkb_keysym_t sym);

        wl_display* m_display = nullptr;
        wlr_backend* m_backend = nullptr;
        wlr_session* m_session = nullptr;
        wlr_renderer* m_renderer = nullptr;
        wlr_allocator* m_allocator = nullptr;
        wlr_ext_foreign_toplevel_list_v1* m_foreign_toplevel_list = nullptr;
        wlr_ext_workspace_manager_v1* m_workspace_manager = nullptr;
        wlr_tearing_control_manager_v1* m_tearing_control_mgr = nullptr;
        wlr_xwayland* m_xwayland = nullptr;
        uint32_t m_mod_key = WLR_MODIFIER_LOGO;
        uint64_t m_next_window_id = 1;

        std::unique_ptr<Config> m_config;
        std::unique_ptr<output::Manager> m_output_manager;
        std::unique_ptr<Scene> m_scene;
        std::unique_ptr<Input> m_input;
        std::unique_ptr<Lock> m_lock;
        std::unique_ptr<ui::ConfigNotification> m_config_notification;
        std::unique_ptr<ui::ExitDialog> m_exit_dialog;
        std::unique_ptr<Bell> m_bell;
        std::unique_ptr<ipc::Server> m_ipc;

        std::vector<std::unique_ptr<Window>> m_windows;
        std::vector<std::unique_ptr<Popup>> m_popups;
        std::vector<pid_t> m_spawned_pids;
        std::vector<wl_event_source*> m_signal_sources;
        Output* m_swipe_output = nullptr;
        std::move_only_function<void(const Window*)> m_window_picker;

        ListenerGroup m_listeners;
        ListenerGroup m_xwayland_listeners;
    };

}
