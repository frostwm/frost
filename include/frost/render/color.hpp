#pragma once

#include "frost/render/egl.hpp"
#include "frost/wlroots.hpp"

#include <cstdint>
#include <vector>

namespace frost::render {

    class ColorLutCache {
    public:
        static constexpr int k_lut_dim = 33;

        ColorLutCache() = default;
        ~ColorLutCache();

        ColorLutCache(const ColorLutCache&) = delete;
        ColorLutCache& operator=(const ColorLutCache&) = delete;

        [[nodiscard]] GLuint get_or_create(wlr_color_transform* transform);
        void clear() noexcept;

    private:
        struct Entry {
            wlr_color_transform* transform = nullptr;
            GLuint tex_3d = 0;
            uint64_t last_used = 0;
        };

        std::vector<Entry> m_entries;
        uint64_t m_tick = 0;
    };

}
