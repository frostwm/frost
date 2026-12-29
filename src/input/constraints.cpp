#include "frost/input/constraints.hpp"
#include "frost/compositor.hpp"
#include "frost/input.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <span>
#include <utility>

namespace frost::input {

    namespace {

        [[nodiscard]] bool clamp_to_region(pixman_region32_t* region, double tx, double ty, double& out_x,
                                           double& out_y) noexcept {
            int nboxes = 0;
            const pixman_box32_t* raw_boxes = pixman_region32_rectangles(region, &nboxes);
            if (!raw_boxes || nboxes <= 0) {
                return false;
            }

            bool found = false;
            double best_dist = std::numeric_limits<double>::infinity();
            for (const auto& b : std::span(raw_boxes, static_cast<size_t>(nboxes))) {
                if (b.x2 <= b.x1 || b.y2 <= b.y1) {
                    continue;
                }
                const double x1 = static_cast<double>(b.x1);
                const double y1 = static_cast<double>(b.y1);
                const double x2 = std::nextafter(static_cast<double>(b.x2), x1);
                const double y2 = std::nextafter(static_cast<double>(b.y2), y1);
                const double cx = std::clamp(tx, x1, x2);
                const double cy = std::clamp(ty, y1, y2);
                const double ddx = tx - cx;
                const double ddy = ty - cy;
                const double dist = (ddx * ddx) + (ddy * ddy);
                if (!found || dist < best_dist) {
                    found = true;
                    best_dist = dist;
                    out_x = cx;
                    out_y = cy;
                }
            }
            return found;
        }

        [[nodiscard]] pixman_region32_t* constraint_region(wlr_pointer_constraint_v1* constraint) noexcept {
            return pixman_region32_not_empty(&constraint->region) ||
                           pixman_region32_not_empty(&constraint->current.region)
                       ? &constraint->region
                       : &constraint->surface->input_region;
        }

        [[nodiscard]] bool region_contains(pixman_region32_t* region, double sx, double sy) noexcept {
            return pixman_region32_contains_point(region, static_cast<int>(std::floor(sx)),
                                                  static_cast<int>(std::floor(sy)), nullptr) != 0;
        }

        template <typename Contains>
        void nudge_inside(double& x, double& y, double prev_x, double prev_y, const Contains& contains) noexcept {
            if (contains(x, y)) {
                return;
            }
            if (contains(prev_x, y)) {
                x = prev_x;
            } else if (contains(x, prev_y)) {
                y = prev_y;
            } else if (contains(prev_x, prev_y)) {
                x = prev_x;
                y = prev_y;
            }
        }

    }

    PointerConstraints::PointerConstraints(Input& input, wl_display* display)
        : m_input(input), m_manager(wlr_pointer_constraints_v1_create(display)) {
        m_listeners.listen(&m_manager->events.new_constraint, this, &PointerConstraints::update);
    }

    PointerConstraints::~PointerConstraints() {
        m_constraint_listeners.clear();
        m_listeners.clear();
    }

    void PointerConstraints::update() {
        auto& seat = m_input.seat();
        wlr_surface* surface = seat.focused_pointer_surface();
        wlr_surface* kb_surface = seat.focused_surface();
        const bool same_root = surface && kb_surface &&
                               (wlr_surface_get_root_surface(surface) == wlr_surface_get_root_surface(kb_surface));
        auto* candidate =
            same_root ? wlr_pointer_constraints_v1_constraint_for_surface(m_manager, surface, seat.raw()) : nullptr;
        if (candidate == m_destroying) {
            candidate = nullptr;
        }

        if (candidate != m_candidate) {
            m_constraint_listeners.clear();
            m_candidate = candidate;
            deactivate();
            if (m_candidate) {
                m_constraint_listeners.listen(&m_candidate->events.set_region, this,
                                              &PointerConstraints::on_set_region);
                m_constraint_listeners.listen(&m_candidate->events.destroy, this, &PointerConstraints::on_destroy);
            }
        }

        try_activate();
    }

    void PointerConstraints::clear() noexcept {
        m_constraint_listeners.clear();
        m_candidate = nullptr;
        deactivate();
    }

    void PointerConstraints::on_pointer_motion() noexcept {
        if (m_candidate && !m_active) {
            try_activate();
        }
    }

    bool PointerConstraints::apply(double& dx, double& dy) const noexcept {
        if (!m_active) {
            return true;
        }
        if (m_active->type == WLR_POINTER_CONSTRAINT_V1_LOCKED) {
            return false;
        }
        int ox = 0;
        int oy = 0;
        if (!m_input.compositor().scene().surface_coords(m_active->surface, ox, oy)) {
            return true;
        }
        const double cursor_x = m_input.cursor().x();
        const double cursor_y = m_input.cursor().y();
        const double sx = cursor_x - ox;
        const double sy = cursor_y - oy;

        pixman_region32_t* region = constraint_region(m_active);
        double confined_x = 0.0;
        double confined_y = 0.0;
        if (!wlr_region_confine(region, sx, sy, sx + dx, sy + dy, &confined_x, &confined_y) &&
            !clamp_to_region(region, sx + dx, sy + dy, confined_x, confined_y)) {
            return false;
        }

        double next_dx = (ox + confined_x) - cursor_x;
        double next_dy = (oy + confined_y) - cursor_y;
        constexpr double neg_inf = -std::numeric_limits<double>::infinity();
        const double prev_dx =
            std::min(std::nextafter(ox + confined_x, neg_inf) - cursor_x, std::nextafter(next_dx, neg_inf));
        const double prev_dy =
            std::min(std::nextafter(oy + confined_y, neg_inf) - cursor_y, std::nextafter(next_dy, neg_inf));
        nudge_inside(next_dx, next_dy, prev_dx, prev_dy, [&](double test_dx, double test_dy) noexcept {
            return region_contains(region, (cursor_x + test_dx) - ox, (cursor_y + test_dy) - oy);
        });

        dx = next_dx;
        dy = next_dy;
        return true;
    }

    bool PointerConstraints::is_inside(wlr_pointer_constraint_v1* constraint) const noexcept {
        if (!constraint) {
            return false;
        }
        int ox = 0;
        int oy = 0;
        if (!m_input.compositor().scene().surface_coords(constraint->surface, ox, oy)) {
            return false;
        }
        return region_contains(constraint_region(constraint), m_input.cursor().x() - ox, m_input.cursor().y() - oy);
    }

    bool PointerConstraints::confine(wlr_pointer_constraint_v1* constraint) noexcept {
        if (!constraint || constraint->type != WLR_POINTER_CONSTRAINT_V1_CONFINED) {
            return false;
        }
        int ox = 0;
        int oy = 0;
        if (!m_input.compositor().scene().surface_coords(constraint->surface, ox, oy)) {
            return false;
        }
        auto& cursor = m_input.cursor();
        pixman_region32_t* region = constraint_region(constraint);
        const double sx = cursor.x() - ox;
        const double sy = cursor.y() - oy;
        if (region_contains(region, sx, sy)) {
            return true;
        }

        double confined_x = 0.0;
        double confined_y = 0.0;
        if (!clamp_to_region(region, sx, sy, confined_x, confined_y)) {
            return false;
        }

        double lx = ox + confined_x;
        double ly = oy + confined_y;
        constexpr double neg_inf = -std::numeric_limits<double>::infinity();
        nudge_inside(lx, ly, std::nextafter(lx, neg_inf), std::nextafter(ly, neg_inf),
                     [&](double test_lx, double test_ly) noexcept {
                         return region_contains(region, test_lx - ox, test_ly - oy);
                     });

        const double prev_x = cursor.x();
        const double prev_y = cursor.y();
        cursor.warp(lx, ly);
        const double final_sx = cursor.x() - ox;
        const double final_sy = cursor.y() - oy;
        if (!region_contains(region, final_sx, final_sy)) {
            cursor.warp(prev_x, prev_y);
            return false;
        }
        m_input.seat().notify_motion(now_msec(), final_sx, final_sy);
        m_input.seat().notify_frame();
        return true;
    }

    void PointerConstraints::try_activate() noexcept {
        if (!m_candidate || m_active == m_candidate) {
            return;
        }
        if (is_inside(m_candidate)) {
            m_active = m_candidate;
            wlr_pointer_constraint_v1_send_activated(m_active);
        }
    }

    void PointerConstraints::deactivate() noexcept {
        if (!m_active) {
            return;
        }
        auto* prev = std::exchange(m_active, nullptr);
        warp_to_hint(prev);
        wlr_pointer_constraint_v1_send_deactivated(prev);
    }

    void PointerConstraints::warp_to_hint(const wlr_pointer_constraint_v1* constraint) const noexcept {
        if (!constraint || constraint->type != WLR_POINTER_CONSTRAINT_V1_LOCKED ||
            !constraint->current.cursor_hint.enabled ||
            constraint->surface != constraint->seat->pointer_state.focused_surface) {
            return;
        }
        const double sx = constraint->current.cursor_hint.x;
        const double sy = constraint->current.cursor_hint.y;

        int lx = 0;
        int ly = 0;
        if (m_input.compositor().scene().surface_coords(constraint->surface, lx, ly)) {
            m_input.cursor().warp(lx + sx, ly + sy);
            wlr_seat_pointer_warp(constraint->seat, sx, sy);
        }
    }

    void PointerConstraints::on_set_region() noexcept {
        if (!m_candidate) {
            return;
        }
        if (m_active == m_candidate) {
            if (m_active->type == WLR_POINTER_CONSTRAINT_V1_CONFINED && !confine(m_active)) {
                deactivate();
            }
            return;
        }
        try_activate();
    }

    void PointerConstraints::on_destroy() {
        auto* destroyed = std::exchange(m_candidate, nullptr);
        auto* active = std::exchange(m_active, nullptr);
        m_constraint_listeners.clear();
        const auto* prev_destroying = std::exchange(m_destroying, destroyed);
        if (active) {
            warp_to_hint(active);
            m_input.cursor().update_focus();
        }
        m_destroying = prev_destroying;
    }

}
