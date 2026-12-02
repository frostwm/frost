#pragma once

#include "frost/wlroots.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace frost {

    [[nodiscard]] inline bool primaries_equal(const wlr_color_primaries& a, const wlr_color_primaries& b) noexcept {
        constexpr float eps = 1e-4f;
        return std::abs(a.red.x - b.red.x) < eps && std::abs(a.red.y - b.red.y) < eps &&
               std::abs(a.green.x - b.green.x) < eps && std::abs(a.green.y - b.green.y) < eps &&
               std::abs(a.blue.x - b.blue.x) < eps && std::abs(a.blue.y - b.blue.y) < eps &&
               std::abs(a.white.x - b.white.x) < eps && std::abs(a.white.y - b.white.y) < eps;
    }

    template <typename Container, typename T>
    constexpr bool erase_unique_ptr(Container& container, const T* target) noexcept {
        auto it = std::ranges::find_if(container, [target](const auto& item) { return item.get() == target; });
        if (it == container.end()) {
            return false;
        }
        auto removed = std::move(*it);
        container.erase(it);
        return true;
    }

    [[nodiscard]] inline wlr_surface* root_popup_parent(wlr_surface* surface) noexcept {
        wlr_surface* root = surface ? wlr_surface_get_root_surface(surface) : nullptr;
        while (auto* xdg_surf = root ? wlr_xdg_surface_try_from_wlr_surface(root) : nullptr) {
            if (xdg_surf->role == WLR_XDG_SURFACE_ROLE_POPUP && xdg_surf->popup && xdg_surf->popup->parent) {
                root = wlr_surface_get_root_surface(xdg_surf->popup->parent);
            } else {
                break;
            }
        }
        return root;
    }

}
