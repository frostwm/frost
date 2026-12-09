#include "frost/lock.hpp"
#include "frost/compositor.hpp"
#include "frost/input.hpp"
#include "frost/log.hpp"
#include "frost/output.hpp"
#include "frost/scene.hpp"
#include "frost/util.hpp"

#include <algorithm>
#include <cstdint>
#include <utility>

namespace frost {

    struct Lock::Surface {
        Output* output = nullptr;
        wlr_session_lock_surface_v1* raw = nullptr;
        scene::Tree* scene_tree = nullptr;
        uint32_t configured_width = 0;
        uint32_t configured_height = 0;
        ListenerGroup listeners;

        Surface() = default;
        ~Surface() {
            listeners.clear();
            if (scene_tree) {
                scene_tree->destroy();
            }
        }

        Surface(const Surface&) = delete;
        Surface& operator=(const Surface&) = delete;

        [[nodiscard]] bool is_mapped() const noexcept { return raw && raw->surface && raw->surface->mapped; }
    };

    Lock::Lock(Compositor& compositor) : m_compositor(compositor) {
        auto* manager = wlr_session_lock_manager_v1_create(m_compositor.display());
        m_listeners.listen(&manager->events.new_lock, this, &Lock::on_new_lock);
    }

    Lock::~Lock() {
        clear_timer();
        m_lock_listeners.clear();
        m_surfaces.clear();
    }

    Lock::Surface* Lock::find_surface(const Output* output) const noexcept {
        if (!output) {
            return nullptr;
        }
        auto it = std::ranges::find_if(m_surfaces, [output](const auto& entry) { return entry->output == output; });
        return it != m_surfaces.end() ? it->get() : nullptr;
    }

    void Lock::configure_surface(Surface& entry) {
        if (!entry.raw || !entry.output) {
            return;
        }
        const wlr_box box = entry.output->layout_box();
        if (entry.scene_tree) {
            entry.scene_tree->set_enabled(entry.output->is_enabled());
            entry.scene_tree->set_position(box.x, box.y);
        }
        int eff_width = 0;
        int eff_height = 0;
        if ((box.width <= 0 || box.height <= 0) && entry.output->raw()) {
            wlr_output_effective_resolution(entry.output->raw(), &eff_width, &eff_height);
        }
        const uint32_t width =
            box.width > 0 ? static_cast<uint32_t>(box.width) : (eff_width > 0 ? static_cast<uint32_t>(eff_width) : 1);
        const uint32_t height = box.height > 0 ? static_cast<uint32_t>(box.height)
                                               : (eff_height > 0 ? static_cast<uint32_t>(eff_height) : 1);
        if (entry.configured_width == width && entry.configured_height == height) {
            return;
        }
        entry.configured_width = width;
        entry.configured_height = height;
        wlr_session_lock_surface_v1_configure(entry.raw, width, height);
    }

    void Lock::on_new_lock(wlr_session_lock_v1* lock) {
        if (m_lock) {
            log_error("session lock already active, rejecting new lock");
            wlr_session_lock_v1_destroy(lock);
            return;
        }

        m_lock = lock;
        m_locked_sent = false;
        m_unlocked = false;

        if (m_persistent) {
            log_info("session lock client attached to existing locked session");
        }
        m_compositor.on_session_locked(m_persistent);

        m_lock_listeners.listen(&lock->events.new_surface, this, &Lock::on_new_surface);
        m_lock_listeners.listen(&lock->events.unlock, this, &Lock::on_unlock);
        m_lock_listeners.listen(&lock->events.destroy, this, &Lock::on_destroy);

        try_send_locked();

        if (!m_locked_sent) {
            wl_event_loop* loop = wl_display_get_event_loop(m_compositor.display());
            if (loop) {
                m_timer = wl_event_loop_add_timer(
                    loop,
                    [](void* data) -> int {
                        auto* self = static_cast<Lock*>(data);
                        self->send_locked();
                        return 0;
                    },
                    this);
                if (m_timer) {
                    wl_event_source_timer_update(m_timer, 1000);
                }
            }
        }
    }

    void Lock::on_new_surface(wlr_session_lock_surface_v1* lock_surface) {
        Output* output = m_compositor.output_from_wlr(lock_surface->output);
        if (!output) {
            log_error("lock surface requested for unknown output");
            return;
        }
        if (find_surface(output)) {
            log_error("duplicate lock surface requested for output");
            return;
        }

        auto entry = std::make_unique<Surface>();
        entry->output = output;
        entry->raw = lock_surface;
        entry->scene_tree = m_compositor.scene().lock_surfaces()->create_tree();
        if (entry->scene_tree) {
            scene::create_subsurface_tree(entry->scene_tree, lock_surface->surface);
        }
        Surface* raw_entry = entry.get();
        entry->listeners.listen(&lock_surface->surface->events.map, this, &Lock::on_surface_map);
        entry->listeners.listen(&lock_surface->events.destroy,
                                [this, raw_entry](void*) { on_surface_destroy(raw_entry); });
        m_surfaces.push_back(std::move(entry));
        configure_surface(*raw_entry);
    }

    void Lock::on_surface_map() {
        m_compositor.refocus();
        try_send_locked();
    }

    void Lock::on_surface_destroy(Surface* entry) {
        if (erase_unique_ptr(m_surfaces, entry)) {
            m_compositor.refocus();
        }
    }

    void Lock::on_unlock() {
        m_unlocked = true;
    }

    void Lock::on_destroy() {
        m_lock_listeners.clear();
        clear_timer();
        m_lock = nullptr;
        m_locked_sent = false;
        const bool unlocked = std::exchange(m_unlocked, false);

        m_surfaces.clear();

        if (unlocked || !m_persistent) {
            m_persistent = false;
            m_compositor.on_session_unlocked();
        } else {
            log_info("session lock client died; session remains locked");
            m_compositor.refocus();
        }
    }

    void Lock::clear_timer() noexcept {
        if (m_timer) {
            wl_event_source_remove(m_timer);
            m_timer = nullptr;
        }
    }

    void Lock::try_send_locked() {
        if (m_locked_sent || !m_lock) {
            return;
        }
        for (const auto& out : m_compositor.outputs()) {
            if (!out->is_enabled()) {
                continue;
            }
            const Surface* entry = find_surface(out.get());
            if (!entry || !entry->is_mapped()) {
                return;
            }
        }
        send_locked();
    }

    void Lock::send_locked() {
        if (m_locked_sent || !m_lock) {
            return;
        }
        m_locked_sent = true;
        m_persistent = true;
        clear_timer();
        wlr_session_lock_v1_send_locked(m_lock);
    }

    void Lock::sync() {
        if (!is_locked()) {
            return;
        }
        m_compositor.scene().update_lock_background(m_compositor.outputs());
        for (const auto& entry : m_surfaces) {
            configure_surface(*entry);
        }
        try_send_locked();
    }

    void Lock::remove_output(const Output* output) noexcept {
        if (!output) {
            return;
        }
        std::erase_if(m_surfaces, [output](const auto& entry) { return entry->output == output; });
    }

    wlr_surface* Lock::target_surface() noexcept {
        if (!m_lock) {
            return nullptr;
        }
        Output* focused = m_compositor.focused_output();
        m_compositor.set_focused_output(focused);
        if (const Surface* entry = find_surface(focused); entry && entry->is_mapped()) {
            return entry->raw->surface;
        }
        wlr_surface* cur = m_compositor.input().seat().focused_surface();
        if (const auto* out = output_from_surface(cur); out && out->is_enabled()) {
            return cur;
        }
        for (const auto& out : m_compositor.outputs()) {
            if (!out->is_enabled()) {
                continue;
            }
            if (const Surface* entry = find_surface(out.get()); entry && entry->is_mapped()) {
                return entry->raw->surface;
            }
        }
        return nullptr;
    }

    wlr_surface* Lock::surface_for_output(const Output* output) const noexcept {
        const Surface* entry = find_surface(output);
        return (entry && entry->raw) ? entry->raw->surface : nullptr;
    }

    Output* Lock::output_from_surface(wlr_surface* surface) const noexcept {
        if (!surface) {
            return nullptr;
        }
        wlr_surface* root = wlr_surface_get_root_surface(surface);
        auto it = std::ranges::find_if(m_surfaces,
                                       [root](const auto& entry) { return entry->raw && entry->raw->surface == root; });
        return it != m_surfaces.end() ? (*it)->output : nullptr;
    }

}
