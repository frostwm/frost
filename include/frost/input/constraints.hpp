#pragma once

#include "frost/listener.hpp"
#include "frost/wlroots.hpp"

namespace frost {
    class Input;
}

namespace frost::input {

    class PointerConstraints {
    public:
        PointerConstraints(Input& input, wl_display* display);
        ~PointerConstraints();

        PointerConstraints(const PointerConstraints&) = delete;
        PointerConstraints& operator=(const PointerConstraints&) = delete;

        [[nodiscard]] bool is_locked() const noexcept {
            return m_active && m_active->type == WLR_POINTER_CONSTRAINT_V1_LOCKED;
        }

        void update();
        void clear() noexcept;
        void on_pointer_motion() noexcept;
        [[nodiscard]] bool apply(double& dx, double& dy) const noexcept;

    private:
        [[nodiscard]] bool is_inside(wlr_pointer_constraint_v1* constraint) const noexcept;
        [[nodiscard]] bool confine(wlr_pointer_constraint_v1* constraint) noexcept;
        void try_activate() noexcept;
        void deactivate() noexcept;
        void warp_to_hint(const wlr_pointer_constraint_v1* constraint) const noexcept;
        void on_set_region() noexcept;
        void on_destroy();

        Input& m_input;
        wlr_pointer_constraints_v1* m_manager = nullptr;
        wlr_pointer_constraint_v1* m_candidate = nullptr;
        wlr_pointer_constraint_v1* m_active = nullptr;
        const wlr_pointer_constraint_v1* m_destroying = nullptr;
        ListenerGroup m_listeners;
        ListenerGroup m_constraint_listeners;
    };

}
