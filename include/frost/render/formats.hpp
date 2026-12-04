#pragma once

#include "frost/render/egl.hpp"
#include "frost/wlroots.hpp"

#include <cstdint>

namespace frost::render {

    struct PixelFormat {
        uint32_t drm_format = 0;
        GLint gl_internal_format = 0;
        GLenum gl_format = 0;
        GLenum gl_type = 0;
        uint32_t bytes_per_pixel = 4;
        bool has_alpha = true;
        bool can_read_pixels = true;
        bool requires_bgra_ext = false;
        bool requires_float_ext = false;

        [[nodiscard]] constexpr GLint fbo_internal_format() const noexcept {
            return requires_bgra_ext ? GL_RGBA8 : gl_internal_format;
        }
        [[nodiscard]] constexpr GLenum fbo_format() const noexcept { return requires_bgra_ext ? GL_RGBA : gl_format; }
    };

    [[nodiscard]] const PixelFormat* find_pixel_format(uint32_t drm_format) noexcept;
    [[nodiscard]] bool pixel_format_supported(const PixelFormat& fmt, const GlExtensions& exts) noexcept;
    [[nodiscard]] bool pixel_format_read_supported(const PixelFormat& fmt, const GlExtensions& exts) noexcept;
    [[nodiscard]] bool pixel_format_has_alpha(uint32_t drm_format) noexcept;

    class FormatTable {
    public:
        FormatTable() = default;
        ~FormatTable();

        FormatTable(const FormatTable&) = delete;
        FormatTable& operator=(const FormatTable&) = delete;

        void init(const Egl& egl, bool supports_external_oes);

        [[nodiscard]] const wlr_drm_format_set* dmabuf_texture_formats() const noexcept {
            return &m_dmabuf_texture_formats;
        }
        [[nodiscard]] const wlr_drm_format_set* dmabuf_render_formats() const noexcept {
            return &m_dmabuf_render_formats;
        }
        [[nodiscard]] const wlr_drm_format_set* shm_texture_formats() const noexcept { return &m_shm_texture_formats; }
        [[nodiscard]] const wlr_drm_format_set* shm_render_formats() const noexcept { return &m_shm_render_formats; }
        [[nodiscard]] bool is_external_only(uint32_t drm_format, uint64_t modifier) const noexcept;

    private:
        wlr_drm_format_set m_dmabuf_texture_formats{};
        wlr_drm_format_set m_dmabuf_render_formats{};
        wlr_drm_format_set m_shm_texture_formats{};
        wlr_drm_format_set m_shm_render_formats{};
        wlr_drm_format_set m_external_only_formats{};
    };

}
