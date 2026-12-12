#include "frost/ui/render.hpp"
#include "frost/log.hpp"

#include <cairo.h>
#include <drm_fourcc.h>
#include <pango/pangocairo.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <numbers>
#include <type_traits>
#include <utility>

namespace frost::ui {

    namespace {

        struct CairoSurfaceDeleter {
            void operator()(cairo_surface_t* s) const noexcept {
                if (s) {
                    cairo_surface_destroy(s);
                }
            }
        };

        struct CairoDeleter {
            void operator()(cairo_t* cr) const noexcept {
                if (cr) {
                    cairo_destroy(cr);
                }
            }
        };

        struct GObjectUnref {
            void operator()(void* obj) const noexcept {
                if (obj) {
                    g_object_unref(obj);
                }
            }
        };

        struct PangoFontDescDeleter {
            void operator()(PangoFontDescription* desc) const noexcept {
                if (desc) {
                    pango_font_description_free(desc);
                }
            }
        };

        using UniqueCairoSurface = std::unique_ptr<cairo_surface_t, CairoSurfaceDeleter>;
        using UniqueCairo = std::unique_ptr<cairo_t, CairoDeleter>;
        using UniquePangoLayout = std::unique_ptr<PangoLayout, GObjectUnref>;
        using UniquePangoFontDesc = std::unique_ptr<PangoFontDescription, PangoFontDescDeleter>;

        struct CairoBuffer {
            wlr_buffer base{};
            cairo_surface_t* surface = nullptr;
        };
        static_assert(std::is_standard_layout_v<CairoBuffer>);

        void cairo_buffer_destroy(wlr_buffer* wlr_buf) {
            auto* buf = reinterpret_cast<CairoBuffer*>(wlr_buf);
            wlr_buffer_finish(&buf->base);
            if (buf->surface) {
                cairo_surface_destroy(buf->surface);
                buf->surface = nullptr;
            }
            delete buf;
        }

        bool cairo_buffer_begin_data_ptr_access(wlr_buffer* wlr_buf, uint32_t flags, void** data, uint32_t* format,
                                                size_t* stride) {
            if ((flags & WLR_BUFFER_DATA_PTR_ACCESS_WRITE) != 0) {
                return false;
            }
            auto* buf = reinterpret_cast<CairoBuffer*>(wlr_buf);
            if (!buf->surface) {
                return false;
            }
            const int s = cairo_image_surface_get_stride(buf->surface);
            if (s <= 0) {
                return false;
            }
            *data = cairo_image_surface_get_data(buf->surface);
            *format = DRM_FORMAT_ARGB8888;
            *stride = static_cast<size_t>(s);
            return *data != nullptr;
        }

        void cairo_buffer_end_data_ptr_access(wlr_buffer* /*wlr_buf*/) {}

        constexpr wlr_buffer_impl cairo_buffer_impl{
            .destroy = cairo_buffer_destroy,
            .get_dmabuf = nullptr,
            .get_shm = nullptr,
            .begin_data_ptr_access = cairo_buffer_begin_data_ptr_access,
            .end_data_ptr_access = cairo_buffer_end_data_ptr_access,
        };

        [[nodiscard]] float sanitize_scale(float scale) noexcept {
            return std::isfinite(scale) ? std::clamp(scale, 0.1f, 10.0f) : 1.0f;
        }

        [[nodiscard]] int scale_key(float scale) noexcept {
            return static_cast<int>(std::lround(sanitize_scale(scale) * 1000.0f));
        }

        void append_rounded_rect_path(cairo_t* cr, double x, double y, double w, double h, double radius,
                                      double power) noexcept {
            const double r = std::min({std::max(0.0, radius), w * 0.5, h * 0.5});
            if (r <= 0.0) {
                cairo_rectangle(cr, x, y, w, h);
                return;
            }

            constexpr double half_pi = std::numbers::pi * 0.5;
            const double p = std::isfinite(power) ? std::clamp(power, 1.0, 10.0) : 2.0;
            if (std::abs(p - 2.0) < 1e-3) {
                cairo_new_sub_path(cr);
                cairo_arc(cr, x + w - r, y + r, r, -half_pi, 0.0);
                cairo_arc(cr, x + w - r, y + h - r, r, 0.0, half_pi);
                cairo_arc(cr, x + r, y + h - r, r, half_pi, std::numbers::pi);
                cairo_arc(cr, x + r, y + r, r, std::numbers::pi, 3.0 * half_pi);
                cairo_close_path(cr);
                return;
            }

            const double exp = 2.0 / p;
            const int steps = std::clamp(static_cast<int>(std::ceil(r * 0.75)), 8, 64);
            const double cx_l = x + r;
            const double cx_r = x + w - r;
            const double cy_t = y + r;
            const double cy_b = y + h - r;

            auto trace_corner = [&](double cx, double cy, double sx, double sy, bool flip) noexcept {
                for (int i = 1; i <= steps; ++i) {
                    const double theta = (static_cast<double>(i) / steps) * half_pi;
                    const double a = r * std::pow(std::sin(theta), exp);
                    const double b = r * std::pow(std::cos(theta), exp);
                    cairo_line_to(cr, cx + (sx * (flip ? b : a)), cy + (sy * (flip ? a : b)));
                }
            };

            cairo_move_to(cr, cx_r, y);
            trace_corner(cx_r, cy_t, 1.0, -1.0, false);
            cairo_line_to(cr, x + w, cy_b);
            trace_corner(cx_r, cy_b, 1.0, 1.0, true);
            cairo_line_to(cr, cx_l, y + h);
            trace_corner(cx_l, cy_b, -1.0, 1.0, false);
            cairo_line_to(cr, x, cy_t);
            trace_corner(cx_l, cy_t, -1.0, -1.0, true);
            cairo_close_path(cr);
        }

    }

    Buffer::Buffer(wlr_buffer* buffer, int logical_width, int logical_height) noexcept
        : m_buffer(buffer), m_logical_width(logical_width), m_logical_height(logical_height) {}

    Buffer::~Buffer() {
        reset();
    }

    Buffer::Buffer(Buffer&& other) noexcept
        : m_buffer(std::exchange(other.m_buffer, nullptr)), m_logical_width(std::exchange(other.m_logical_width, 0)),
          m_logical_height(std::exchange(other.m_logical_height, 0)) {}

    Buffer& Buffer::operator=(Buffer&& other) noexcept {
        if (this != &other) {
            reset();
            m_buffer = std::exchange(other.m_buffer, nullptr);
            m_logical_width = std::exchange(other.m_logical_width, 0);
            m_logical_height = std::exchange(other.m_logical_height, 0);
        }
        return *this;
    }

    void Buffer::reset() noexcept {
        if (m_buffer) {
            wlr_buffer_drop(m_buffer);
            m_buffer = nullptr;
        }
        m_logical_width = 0;
        m_logical_height = 0;
    }

    Buffer render_text_box(const TextBoxStyle& style, float scale) {
        if (style.markup.empty() || style.markup.size() > static_cast<size_t>(std::numeric_limits<int>::max())) {
            log_error("text box markup is empty or too large");
            return {};
        }

        const double s = static_cast<double>(sanitize_scale(scale));
        const int pad_y =
            std::max(0, static_cast<int>(std::lround(static_cast<double>(std::max(0, style.padding)) * s)));
        const int raw_pad_x = style.padding_x > 0 ? style.padding_x : style.padding;
        const int pad_x = std::max(0, static_cast<int>(std::lround(static_cast<double>(std::max(0, raw_pad_x)) * s)));
        const char* font_name = (style.font && *style.font != '\0') ? style.font : "sans 14px";

        UniquePangoFontDesc font(pango_font_description_from_string(font_name));
        if (!font) {
            log_error("failed to parse font description '{}'", font_name);
            return {};
        }
        const int base_size = pango_font_description_get_size(font.get());
        pango_font_description_set_absolute_size(
            font.get(), std::round(static_cast<double>(base_size > 0 ? base_size : 14 * PANGO_SCALE) * s));

        auto setup_layout = [&font, &style](cairo_t* cr) -> UniquePangoLayout {
            UniquePangoLayout layout(pango_cairo_create_layout(cr));
            if (!layout) {
                return nullptr;
            }
            pango_context_set_round_glyph_positions(pango_layout_get_context(layout.get()), FALSE);
            pango_layout_set_font_description(layout.get(), font.get());
            pango_layout_set_alignment(layout.get(), style.center_align ? PANGO_ALIGN_CENTER : PANGO_ALIGN_LEFT);
            pango_layout_set_markup(layout.get(), style.markup.data(), static_cast<int>(style.markup.size()));
            return layout;
        };

        UniqueCairoSurface probe_surface(cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 0, 0));
        if (!probe_surface || cairo_surface_status(probe_surface.get()) != CAIRO_STATUS_SUCCESS) {
            log_error("failed to create probe cairo surface for text box");
            return {};
        }
        UniqueCairo probe_cr(cairo_create(probe_surface.get()));
        if (!probe_cr || cairo_status(probe_cr.get()) != CAIRO_STATUS_SUCCESS) {
            log_error("failed to create probe cairo context for text box");
            return {};
        }

        const UniquePangoLayout probe_layout = setup_layout(probe_cr.get());
        if (!probe_layout) {
            log_error("failed to create pango layout for text box");
            return {};
        }

        PangoRectangle logical{};
        pango_layout_get_pixel_extents(probe_layout.get(), nullptr, &logical);
        if (logical.width <= 0 || logical.height <= 0) {
            log_error("text box pango layout produced empty bounds");
            return {};
        }

        const int width = logical.width + (pad_x * 2);
        const int height = logical.height + (pad_y * 2);

        UniqueCairoSurface surface(cairo_image_surface_create(CAIRO_FORMAT_ARGB32, width, height));
        if (!surface || cairo_surface_status(surface.get()) != CAIRO_STATUS_SUCCESS) {
            log_error("failed to create cairo surface for text box");
            return {};
        }
        UniqueCairo cr(cairo_create(surface.get()));
        if (!cr || cairo_status(cr.get()) != CAIRO_STATUS_SUCCESS) {
            log_error("failed to create cairo context for text box");
            return {};
        }

        const double bw = style.border_width > 0
                              ? std::max(1.0, std::round((static_cast<double>(style.border_width) / 2.0) * s))
                              : 0.0;
        const double inner_r = static_cast<double>(std::max(0, style.corner_radius)) * s;
        const double outer_r = (inner_r > 0.0) ? (inner_r + bw) : 0.0;
        const double power = static_cast<double>(style.corner_power);

        if (bw > 0.0) {
            append_rounded_rect_path(cr.get(), 0.0, 0.0, width, height, outer_r, power);
            cairo_set_source_rgb(cr.get(), style.border_color[0], style.border_color[1], style.border_color[2]);
            cairo_fill(cr.get());

            const double inner_w = static_cast<double>(width) - (2.0 * bw);
            const double inner_h = static_cast<double>(height) - (2.0 * bw);
            if (inner_w > 0.0 && inner_h > 0.0) {
                append_rounded_rect_path(cr.get(), bw, bw, inner_w, inner_h, inner_r, power);
                cairo_set_source_rgb(cr.get(), style.bg_color[0], style.bg_color[1], style.bg_color[2]);
                cairo_fill_preserve(cr.get());
                cairo_clip(cr.get());
            }
        } else {
            append_rounded_rect_path(cr.get(), 0.0, 0.0, width, height, inner_r, power);
            cairo_set_source_rgb(cr.get(), style.bg_color[0], style.bg_color[1], style.bg_color[2]);
            cairo_fill_preserve(cr.get());
            cairo_clip(cr.get());
        }

        cairo_move_to(cr.get(), pad_x - logical.x, pad_y - logical.y);
        const UniquePangoLayout layout = setup_layout(cr.get());
        if (!layout) {
            log_error("failed to create pango layout for text box");
            return {};
        }

        cairo_set_source_rgb(cr.get(), style.fg_color[0], style.fg_color[1], style.fg_color[2]);
        pango_cairo_show_layout(cr.get(), layout.get());

        if (cairo_status(cr.get()) != CAIRO_STATUS_SUCCESS) {
            log_error("cairo error while rendering text box");
            return {};
        }
        cr.reset();
        cairo_surface_flush(surface.get());
        if (cairo_surface_status(surface.get()) != CAIRO_STATUS_SUCCESS) {
            log_error("cairo surface error while flushing text box");
            return {};
        }

        auto* buffer = new CairoBuffer{};
        buffer->surface = surface.release();
        wlr_buffer_init(&buffer->base, &cairo_buffer_impl, width, height);

        const int logical_w = std::max(1, static_cast<int>(std::lround(static_cast<double>(width) / s)));
        const int logical_h = std::max(1, static_cast<int>(std::lround(static_cast<double>(height) / s)));
        return Buffer(&buffer->base, logical_w, logical_h);
    }

    const Buffer* ScaleCache::get(float scale, const TextBoxStyle& style) {
        if (!m_style || !m_style->matches(style)) {
            m_buffers.clear();
            m_style = StyleKey::from(style);
        }

        const int key = scale_key(scale);
        if (const auto it = m_buffers.find(key); it != m_buffers.end()) {
            return &it->second;
        }

        Buffer entry = render_text_box(style, static_cast<float>(key) / 1000.0f);
        if (!entry) {
            return nullptr;
        }
        const auto [it, _] = m_buffers.emplace(key, std::move(entry));
        return &it->second;
    }

    const Buffer* ScaleCache::get_or_fallback(float scale, const TextBoxStyle& style) {
        if (const Buffer* buf = get(scale, style)) {
            return buf;
        }
        if (scale_key(scale) == scale_key(1.0f)) {
            return nullptr;
        }
        return get(1.0f, style);
    }

}
