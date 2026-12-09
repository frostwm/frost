#pragma once

#include "frost/wlroots.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <string_view>
#include <utility>

namespace frost {

    inline constexpr auto output_transform_table = std::to_array<std::pair<std::string_view, wl_output_transform>>({
        {"normal", WL_OUTPUT_TRANSFORM_NORMAL},
        {"90", WL_OUTPUT_TRANSFORM_90},
        {"180", WL_OUTPUT_TRANSFORM_180},
        {"270", WL_OUTPUT_TRANSFORM_270},
        {"flipped", WL_OUTPUT_TRANSFORM_FLIPPED},
        {"flipped-90", WL_OUTPUT_TRANSFORM_FLIPPED_90},
        {"flipped-180", WL_OUTPUT_TRANSFORM_FLIPPED_180},
        {"flipped-270", WL_OUTPUT_TRANSFORM_FLIPPED_270},
    });

    [[nodiscard]] constexpr std::string_view output_transform_name(wl_output_transform transform) noexcept {
        for (const auto& [name, val] : output_transform_table) {
            if (val == transform) {
                return name;
            }
        }
        return "normal";
    }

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

    class PixmanRegion {
    public:
        PixmanRegion() noexcept { pixman_region32_init(&m_region); }
        PixmanRegion(int x, int y, int width, int height) noexcept {
            pixman_region32_init_rect(&m_region, x, y, static_cast<unsigned>(std::max(0, width)),
                                      static_cast<unsigned>(std::max(0, height)));
        }
        explicit PixmanRegion(const wlr_box& box) noexcept : PixmanRegion(box.x, box.y, box.width, box.height) {}
        ~PixmanRegion() { pixman_region32_fini(&m_region); }

        PixmanRegion(const PixmanRegion&) = delete;
        PixmanRegion& operator=(const PixmanRegion&) = delete;

        PixmanRegion(PixmanRegion&& other) noexcept : m_region(other.m_region) {
            pixman_region32_init(&other.m_region);
        }
        PixmanRegion& operator=(PixmanRegion&& other) noexcept {
            if (this != &other) {
                pixman_region32_fini(&m_region);
                m_region = other.m_region;
                pixman_region32_init(&other.m_region);
            }
            return *this;
        }

        [[nodiscard]] pixman_region32_t* get() noexcept { return &m_region; }
        [[nodiscard]] const pixman_region32_t* get() const noexcept { return &m_region; }
        [[nodiscard]] bool not_empty() const noexcept {
            return pixman_region32_not_empty(const_cast<pixman_region32_t*>(&m_region)) != 0;
        }

    private:
        pixman_region32_t m_region{};
    };

}
