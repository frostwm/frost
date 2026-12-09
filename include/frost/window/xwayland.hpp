#pragma once

#include "frost/listener.hpp"
#include "frost/window.hpp"

namespace frost::window {

    class XWayland final : public Window {
    public:
        XWayland(Compositor& compositor, wlr_xwayland_surface* surface);
        ~XWayland() override;

        XWayland(const XWayland&) = delete;
        XWayland& operator=(const XWayland&) = delete;

        [[nodiscard]] std::optional<pid_t> pid() const noexcept override;
        [[nodiscard]] wlr_surface* surface() const noexcept override;
        [[nodiscard]] bool is_xwayland() const noexcept override { return true; }
        [[nodiscard]] wlr_xwayland_surface* raw() const noexcept { return m_surface; }
        [[nodiscard]] bool is_modal() const noexcept override;
        void apply_resize(int w, int h) noexcept override;
        [[nodiscard]] bool restack_native(const Window* prev) noexcept override;
        void close() noexcept override;

    protected:
        void before_map() noexcept override;
        void after_map() noexcept override;
        [[nodiscard]] std::pair<int, int> preferred_size() const noexcept override;
        void apply_activated(bool activated) noexcept override;
        void apply_fullscreen(bool fullscreen) noexcept override;
        void apply_maximized(bool maximized) noexcept override;
        void configure_position(int x, int y) noexcept override;
        [[nodiscard]] bool configure_geometry(const wlr_box& box) noexcept override;
        [[nodiscard]] Window* query_parent() const noexcept override;
        [[nodiscard]] bool wants_floating() const noexcept override;

    private:
        void on_associate();
        void on_dissociate();
        void on_commit();
        void on_request_configure(wlr_xwayland_surface_configure_event* event);
        void on_request_activate();
        void on_request_maximize();
        void on_request_fullscreen();
        void on_set_title();
        void on_set_app_id();
        void update_floating();
        void on_set_hints();
        void on_request_demands_attention();
        void on_set_override_redirect();

        wlr_xwayland_surface* m_surface = nullptr;
        bool m_hints_urgent = false;

        ListenerGroup m_listeners;
        ListenerGroup m_surface_listeners;
    };

}
