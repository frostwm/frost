#pragma once

#include "frost/wlroots.hpp"

#include <array>
#include <cmath>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>

namespace frost::ui {

    struct TextBoxStyle {
        std::string_view markup;
        const char* font = "sans 14px";
        int padding = 16;
        int padding_x = 0;
        int border_width = 8;
        int corner_radius = 0;
        float corner_power = 2.0f;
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
        void clear() noexcept {
            m_buffers.clear();
            m_style.reset();
        }

    private:
        struct StyleKey {
            std::string markup;
            std::string font;
            int padding = 0;
            int padding_x = 0;
            int border_width = 0;
            int corner_radius = 0;
            float corner_power = 2.0f;
            std::array<double, 3> bg_color{};
            std::array<double, 3> fg_color{};
            std::array<double, 3> border_color{};
            bool center_align = false;

            [[nodiscard]] bool matches(const TextBoxStyle& style) const noexcept {
                const std::string_view font_sv = style.font ? std::string_view(style.font) : std::string_view{};
                return markup == style.markup && font == font_sv && padding == style.padding &&
                       padding_x == style.padding_x && border_width == style.border_width &&
                       corner_radius == style.corner_radius && std::abs(corner_power - style.corner_power) < 1e-3f &&
                       bg_color == style.bg_color && fg_color == style.fg_color && border_color == style.border_color &&
                       center_align == style.center_align;
            }

            [[nodiscard]] static StyleKey from(const TextBoxStyle& style) {
                return {
                    .markup = std::string(style.markup),
                    .font = style.font ? std::string(style.font) : std::string{},
                    .padding = style.padding,
                    .padding_x = style.padding_x,
                    .border_width = style.border_width,
                    .corner_radius = style.corner_radius,
                    .corner_power = style.corner_power,
                    .bg_color = style.bg_color,
                    .fg_color = style.fg_color,
                    .border_color = style.border_color,
                    .center_align = style.center_align,
                };
            }
        };

        std::optional<StyleKey> m_style;
        std::unordered_map<int, Buffer> m_buffers;
    };

}
