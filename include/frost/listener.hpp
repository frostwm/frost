#pragma once

#include "frost/wlroots.hpp"

#include <deque>
#include <functional>
#include <type_traits>
#include <utility>

namespace frost {

    class WlListener final {
    public:
        using Callback = std::move_only_function<void(void*)>;

        WlListener() = default;
        WlListener(wl_signal* signal, Callback callback) noexcept { connect(signal, std::move(callback)); }

        ~WlListener() { reset(); }

        WlListener(const WlListener&) = delete;
        WlListener& operator=(const WlListener&) = delete;
        WlListener(WlListener&&) = delete;
        WlListener& operator=(WlListener&&) = delete;

        [[nodiscard]] bool is_connected() const noexcept { return m_hook.listener.link.prev != nullptr; }

        void connect(wl_signal* signal, Callback callback) noexcept { attach(signal, std::move(callback), false); }

        template <typename Owner, typename Base>
        void connect(wl_signal* signal, Owner* owner, void (Base::*method)()) {
            connect(signal, [owner, method](void*) { (owner->*method)(); });
        }

        template <typename Owner, typename Base, typename EventType>
        void connect(wl_signal* signal, Owner* owner, void (Base::*method)(EventType*)) {
            connect(signal, [owner, method](void* data) { (owner->*method)(static_cast<EventType*>(data)); });
        }

        void connect_once(wl_signal* signal, Callback callback) noexcept { attach(signal, std::move(callback), true); }

        template <typename Owner, typename Base>
        void connect_once(wl_signal* signal, Owner* owner, void (Base::*method)()) {
            connect_once(signal, [owner, method](void*) { (owner->*method)(); });
        }

        void reset() noexcept {
            unlink();
            m_callback = nullptr;
            m_once = false;
        }

    private:
        struct Hook {
            wl_listener listener{};
            WlListener* owner = nullptr;
        };
        static_assert(std::is_standard_layout_v<Hook>);

        void attach(wl_signal* signal, Callback callback, bool once) noexcept {
            reset();
            if (!signal || !callback) {
                return;
            }
            m_hook.owner = this;
            m_hook.listener.notify = &WlListener::handle_notify;
            m_callback = std::move(callback);
            m_once = once;
            wl_signal_add(signal, &m_hook.listener);
        }

        void unlink() noexcept {
            if (m_hook.listener.link.prev != nullptr) {
                wl_list_remove(&m_hook.listener.link);
                m_hook.listener.link.prev = nullptr;
                m_hook.listener.link.next = nullptr;
            }
        }

        static void handle_notify(wl_listener* listener, void* data) {
            auto* hook = reinterpret_cast<Hook*>(listener);
            WlListener* self = hook->owner;
            if (!self || !self->m_callback) {
                return;
            }
            if (self->m_once) {
                self->unlink();
                auto cb = std::move(self->m_callback);
                self->m_once = false;
                cb(data);
                return;
            }
            self->m_callback(data);
        }

        Hook m_hook{};
        Callback m_callback;
        bool m_once = false;
    };

    class ListenerGroup {
    public:
        ListenerGroup() = default;
        ~ListenerGroup() = default;

        ListenerGroup(const ListenerGroup&) = delete;
        ListenerGroup& operator=(const ListenerGroup&) = delete;
        ListenerGroup(ListenerGroup&&) noexcept = delete;
        ListenerGroup& operator=(ListenerGroup&&) noexcept = delete;

        template <typename F>
        void listen(wl_signal* signal, F&& callback) {
            m_listeners.emplace_back(signal, std::forward<F>(callback));
        }

        template <typename Owner, typename Base>
        void listen(wl_signal* signal, Owner* owner, void (Base::*method)()) {
            listen(signal, [owner, method](void*) { (owner->*method)(); });
        }

        template <typename Owner, typename Base, typename EventType>
        void listen(wl_signal* signal, Owner* owner, void (Base::*method)(EventType*)) {
            listen(signal, [owner, method](void* data) { (owner->*method)(static_cast<EventType*>(data)); });
        }

        void clear() noexcept { m_listeners.clear(); }

    private:
        std::deque<WlListener> m_listeners;
    };

}
