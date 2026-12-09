#pragma once

#include "frost/listener.hpp"
#include "frost/scene/graph.hpp"
#include "frost/wlroots.hpp"

namespace frost {

    class Compositor;
    class Workspace;

    class Popup {
    public:
        virtual ~Popup();

        Popup(const Popup&) = delete;
        Popup& operator=(const Popup&) = delete;

        [[nodiscard]] bool is_visible_on(const wlr_box& output_box) const noexcept;
        [[nodiscard]] virtual wlr_surface* surface() const noexcept = 0;
        [[nodiscard]] virtual scene::Tree* root_tree() const noexcept { return nullptr; }
        [[nodiscard]] virtual bool wants_focus() const noexcept { return false; }
        virtual void set_activated(bool /*activated*/) noexcept {}
        virtual void update_position() noexcept = 0;
        virtual bool dismiss_if_matching(const scene::Tree* /*root*/, const scene::Tree* /*except_root*/) {
            return false;
        }
        virtual void invalidate_subtree(const scene::Tree* /*ancestor*/) noexcept {}

    protected:
        explicit Popup(Compositor& compositor) noexcept : m_compositor(compositor) {}

        [[nodiscard]] virtual scene::Tree* mapped_tree() const noexcept = 0;
        void destroy_wrapper_tree() noexcept;
        void on_destroy();

        Compositor& m_compositor;
        scene::Tree* m_wrapper_tree = nullptr;
        ListenerGroup m_listeners;
    };

    namespace popup {

        class Xdg final : public Popup {
        public:
            Xdg(Compositor& compositor, wlr_xdg_popup* xdg_popup, scene::Tree* root_tree);
            ~Xdg() override;

            Xdg(const Xdg&) = delete;
            Xdg& operator=(const Xdg&) = delete;

            [[nodiscard]] wlr_surface* surface() const noexcept override;
            [[nodiscard]] scene::Tree* root_tree() const noexcept override { return m_root_tree; }
            void update_position() noexcept override;
            bool dismiss_if_matching(const scene::Tree* root, const scene::Tree* except_root) override;
            void invalidate_subtree(const scene::Tree* ancestor) noexcept override;

        protected:
            [[nodiscard]] scene::Tree* mapped_tree() const noexcept override;

        private:
            void unconstrain();
            void on_commit();
            void on_reposition();

            wlr_xdg_popup* m_xdg_popup = nullptr;
            scene::Tree* m_root_tree = nullptr;
        };

        class XWayland final : public Popup {
        public:
            XWayland(Compositor& compositor, wlr_xwayland_surface* xsurface);

            [[nodiscard]] wlr_xwayland_surface* raw() const noexcept { return m_surface; }
            [[nodiscard]] wlr_surface* surface() const noexcept override;
            [[nodiscard]] bool wants_focus() const noexcept override;
            void set_activated(bool activated) noexcept override;
            void update_position() noexcept override;

        protected:
            [[nodiscard]] scene::Tree* mapped_tree() const noexcept override;

        private:
            void on_associate();
            void on_dissociate();
            void on_map();
            void on_unmap();
            void on_request_configure(wlr_xwayland_surface_configure_event* event);
            void on_set_override_redirect();
            void set_workspace(Workspace* workspace);
            void on_workspace_destroy();

            wlr_xwayland_surface* m_surface = nullptr;
            Workspace* m_workspace = nullptr;
            ListenerGroup m_surface_listeners;
            ListenerGroup m_workspace_listeners;
        };

    }

}
