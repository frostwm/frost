#pragma once

#include "frost/wlroots.hpp"

#include <array>
#include <string_view>
#include <unordered_map>

namespace frost::ui {

    struct TextBoxStyle {
        std::string_view markup;
        const char* font = "sans 14px";
        int padding = 16;
        int padding_x = 0;
        int border_width = 8;
        std::array<double, 3> bg_color{0.1, 0.1, 0.1};
        std::array<double, 3> fg_color{1.0, 1.0, 1.0};
        std::array<double, 3> border_color{1.0, 0.3, 0.3};
        bool center_align = false;
    };

    class Buffer {
    public:
        Buffer() noexcept = default;
        Buffer(wlr_buffer* buffer, int logical_width, int logical_height) noexcept;
        ~Buffer();

        Buffer(const Buffer&) = delete;
        Buffer& operator=(const Buffer&) = delete;
        Buffer(Buffer&& other) noexcept;
        Buffer& operator=(Buffer&& other) noexcept;

        [[nodiscard]] wlr_buffer* raw() const noexcept { return m_buffer; }
        [[nodiscard]] int logical_width() const noexcept { return m_logical_width; }
        [[nodiscard]] int logical_height() const noexcept { return m_logical_height; }
        [[nodiscard]] explicit operator bool() const noexcept { return m_buffer != nullptr; }

        void reset() noexcept;

    private:
        wlr_buffer* m_buffer = nullptr;
        int m_logical_width = 0;
        int m_logical_height = 0;
    };

    [[nodiscard]] Buffer render_text_box(const TextBoxStyle& style, float scale);

    class ScaleCache {
    public:
        ScaleCache() = default;
        ~ScaleCache() = default;

        ScaleCache(const ScaleCache&) = delete;
        ScaleCache& operator=(const ScaleCache&) = delete;
        ScaleCache(ScaleCache&&) = delete;
        ScaleCache& operator=(ScaleCache&&) = delete;

        [[nodiscard]] const Buffer* get(float scale, const TextBoxStyle& style);
        [[nodiscard]] const Buffer* get_or_fallback(float scale, const TextBoxStyle& style);
        void clear() noexcept { m_buffers.clear(); }

    private:
        std::unordered_map<int, Buffer> m_buffers;
    };

}
