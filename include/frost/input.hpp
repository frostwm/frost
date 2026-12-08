#pragma once

#include "frost/input/constraints.hpp"
#include "frost/input/cursor.hpp"
#include "frost/input/keyboard.hpp"
#include "frost/input/pointer.hpp"
#include "frost/input/seat.hpp"
#include "frost/listener.hpp"
#include "frost/wlroots.hpp"

#include <chrono>
#include <cstdint>
#include <memory>
#include <vector>

namespace frost {

    namespace input {

        [[nodiscard]] inline uint32_t now_msec() noexcept {
            const auto now = std::chrono::steady_clock::now().time_since_epoch();
            return static_cast<uint32_t>(std::chrono::duration_cast<std::chrono::milliseconds>(now).count());
        }

    }

    class Compositor;

    class Input {
    public:
        explicit Input(Compositor& compositor);
        ~Input() = default;

        Input(const Input&) = delete;
        Input& operator=(const Input&) = delete;

        [[nodiscard]] Compositor& compositor() noexcept { return m_compositor; }
        [[nodiscard]] const Compositor& compositor() const noexcept { return m_compositor; }

        [[nodiscard]] input::Seat& seat() noexcept { return *m_seat; }
        [[nodiscard]] const input::Seat& seat() const noexcept { return *m_seat; }

        [[nodiscard]] input::Cursor& cursor() noexcept { return *m_cursor; }
        [[nodiscard]] const input::Cursor& cursor() const noexcept { return *m_cursor; }

        [[nodiscard]] input::PointerConstraints& constraints() noexcept { return *m_constraints; }
        [[nodiscard]] const input::PointerConstraints& constraints() const noexcept { return *m_constraints; }

        void apply_config();
        void remove_keyboard(input::Keyboard* keyboard);
        void remove_pointer(input::Pointer* pointer);

    private:
        void on_new_input(wlr_input_device* device);
        void on_new_virtual_keyboard(wlr_virtual_keyboard_v1* keyboard);
        void on_new_virtual_pointer(wlr_virtual_pointer_v1_new_pointer_event* event);
        void update_capabilities();

        Compositor& m_compositor;
        std::unique_ptr<input::Seat> m_seat;
        std::unique_ptr<input::Cursor> m_cursor;
        std::unique_ptr<input::PointerConstraints> m_constraints;
        std::vector<std::unique_ptr<input::Keyboard>> m_keyboards;
        std::vector<std::unique_ptr<input::Pointer>> m_pointers;

        ListenerGroup m_listeners;
    };

}
