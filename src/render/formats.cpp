#include "frost/render/formats.hpp"

#include <drm_fourcc.h>

#include <array>
#include <vector>

namespace frost::render {

    namespace {

        constexpr auto k_pixel_formats = std::to_array<PixelFormat>({
            {
                .drm_format = DRM_FORMAT_ARGB8888,
                .gl_internal_format = GL_BGRA_EXT,
                .gl_format = GL_BGRA_EXT,
                .gl_type = GL_UNSIGNED_BYTE,
                .bytes_per_pixel = 4,
                .has_alpha = true,
                .requires_bgra_ext = true,
            },
            {
                .drm_format = DRM_FORMAT_XRGB8888,
                .gl_internal_format = GL_BGRA_EXT,
                .gl_format = GL_BGRA_EXT,
                .gl_type = GL_UNSIGNED_BYTE,
                .bytes_per_pixel = 4,
                .has_alpha = false,
                .requires_bgra_ext = true,
            },
            {
                .drm_format = DRM_FORMAT_ABGR8888,
                .gl_internal_format = GL_RGBA8,
                .gl_format = GL_RGBA,
                .gl_type = GL_UNSIGNED_BYTE,
                .bytes_per_pixel = 4,
                .has_alpha = true,
            },
            {
                .drm_format = DRM_FORMAT_XBGR8888,
                .gl_internal_format = GL_RGBA8,
                .gl_format = GL_RGBA,
                .gl_type = GL_UNSIGNED_BYTE,
                .bytes_per_pixel = 4,
                .has_alpha = false,
            },
            {
                .drm_format = DRM_FORMAT_ABGR2101010,
                .gl_internal_format = GL_RGB10_A2,
                .gl_format = GL_RGBA,
                .gl_type = GL_UNSIGNED_INT_2_10_10_10_REV,
                .bytes_per_pixel = 4,
                .has_alpha = true,
            },
            {
                .drm_format = DRM_FORMAT_XBGR2101010,
                .gl_internal_format = GL_RGB10_A2,
                .gl_format = GL_RGBA,
                .gl_type = GL_UNSIGNED_INT_2_10_10_10_REV,
                .bytes_per_pixel = 4,
                .has_alpha = false,
            },
            {
                .drm_format = DRM_FORMAT_ABGR16161616F,
                .gl_internal_format = GL_RGBA16F,
                .gl_format = GL_RGBA,
                .gl_type = GL_HALF_FLOAT,
                .bytes_per_pixel = 8,
                .has_alpha = true,
                .requires_float_ext = true,
            },
            {
                .drm_format = DRM_FORMAT_XBGR16161616F,
                .gl_internal_format = GL_RGBA16F,
                .gl_format = GL_RGBA,
                .gl_type = GL_HALF_FLOAT,
                .bytes_per_pixel = 8,
                .has_alpha = false,
                .requires_float_ext = true,
            },
            {
                .drm_format = DRM_FORMAT_RGB565,
                .gl_internal_format = GL_RGB565,
                .gl_format = GL_RGB,
                .gl_type = GL_UNSIGNED_SHORT_5_6_5,
                .bytes_per_pixel = 2,
                .has_alpha = false,
                .can_read_pixels = false,
            },
        });

        [[nodiscard]] bool is_opaque_drm_format(uint32_t fmt) noexcept {
            switch (fmt) {
                case DRM_FORMAT_XRGB8888:
                case DRM_FORMAT_XBGR8888:
                case DRM_FORMAT_RGBX8888:
                case DRM_FORMAT_BGRX8888:
                case DRM_FORMAT_XRGB2101010:
                case DRM_FORMAT_XBGR2101010:
                case DRM_FORMAT_RGBX1010102:
                case DRM_FORMAT_BGRX1010102:
                case DRM_FORMAT_XRGB16161616F:
                case DRM_FORMAT_XBGR16161616F:
                case DRM_FORMAT_RGB565:
                case DRM_FORMAT_BGR565:
                case DRM_FORMAT_RGB888:
                case DRM_FORMAT_BGR888:
                case DRM_FORMAT_NV12:
                case DRM_FORMAT_NV21:
                case DRM_FORMAT_NV16:
                case DRM_FORMAT_NV61:
                case DRM_FORMAT_YUV420:
                case DRM_FORMAT_YVU420:
                case DRM_FORMAT_YUV422:
                case DRM_FORMAT_YUV444:
                case DRM_FORMAT_YUYV:
                case DRM_FORMAT_YVYU:
                case DRM_FORMAT_UYVY:
                case DRM_FORMAT_VYUY:
                case DRM_FORMAT_P010:
                case DRM_FORMAT_P012:
                case DRM_FORMAT_P016:
                    return true;
                default:
                    return false;
            }
        }

        [[nodiscard]] bool is_renderable_dmabuf_format(uint32_t fmt, const GlExtensions& exts) noexcept {
            switch (fmt) {
                case DRM_FORMAT_ARGB8888:
                case DRM_FORMAT_XRGB8888:
                case DRM_FORMAT_ABGR8888:
                case DRM_FORMAT_XBGR8888:
                case DRM_FORMAT_ARGB2101010:
                case DRM_FORMAT_XRGB2101010:
                case DRM_FORMAT_ABGR2101010:
                case DRM_FORMAT_XBGR2101010:
                case DRM_FORMAT_RGB565:
                    return true;
                case DRM_FORMAT_ABGR16161616F:
                case DRM_FORMAT_XBGR16161616F:
                case DRM_FORMAT_ARGB16161616F:
                case DRM_FORMAT_XRGB16161616F:
                    return exts.ext_color_buffer_float || exts.ext_color_buffer_half_float;
                default:
                    return false;
            }
        }

    }

    const PixelFormat* find_pixel_format(uint32_t drm_format) noexcept {
        for (const auto& fmt : k_pixel_formats) {
            if (fmt.drm_format == drm_format) {
                return &fmt;
            }
        }
        return nullptr;
    }

    bool pixel_format_supported(const PixelFormat& fmt, const GlExtensions& exts) noexcept {
        if (fmt.requires_bgra_ext && !exts.ext_texture_format_bgra8888) {
            return false;
        }
        if (fmt.requires_float_ext && !exts.ext_color_buffer_float && !exts.ext_color_buffer_half_float) {
            return false;
        }
        return true;
    }

    bool pixel_format_read_supported(const PixelFormat& fmt, const GlExtensions& exts) noexcept {
        if (!fmt.can_read_pixels || !pixel_format_supported(fmt, exts)) {
            return false;
        }
        if (fmt.requires_bgra_ext && !exts.ext_read_format_bgra) {
            return false;
        }
        return true;
    }

    bool pixel_format_has_alpha(uint32_t drm_format) noexcept {
        return !is_opaque_drm_format(drm_format);
    }

    FormatTable::~FormatTable() {
        wlr_drm_format_set_finish(&m_dmabuf_texture_formats);
        wlr_drm_format_set_finish(&m_dmabuf_render_formats);
        wlr_drm_format_set_finish(&m_shm_texture_formats);
        wlr_drm_format_set_finish(&m_shm_render_formats);
        wlr_drm_format_set_finish(&m_external_only_formats);
    }

    void FormatTable::init(const Egl& egl, bool supports_external_oes) {
        const auto& gl_exts = egl.gl_exts();
        const bool allow_ext_oes = supports_external_oes && gl_exts.oes_egl_image_external_essl3;

        for (const auto& fmt : k_pixel_formats) {
            if (!pixel_format_supported(fmt, gl_exts)) {
                continue;
            }
            wlr_drm_format_set_add(&m_shm_texture_formats, fmt.drm_format, DRM_FORMAT_MOD_INVALID);
            wlr_drm_format_set_add(&m_shm_texture_formats, fmt.drm_format, DRM_FORMAT_MOD_LINEAR);
            if (pixel_format_read_supported(fmt, gl_exts)) {
                wlr_drm_format_set_add(&m_shm_render_formats, fmt.drm_format, DRM_FORMAT_MOD_INVALID);
                wlr_drm_format_set_add(&m_shm_render_formats, fmt.drm_format, DRM_FORMAT_MOD_LINEAR);
            }
        }

        const auto& egl_exts = egl.egl_exts();
        const auto& procs = egl.procs();
        if (!egl_exts.image_base || !egl_exts.dmabuf_import || !gl_exts.oes_egl_image) {
            return;
        }

        if (egl_exts.dmabuf_import_modifiers && procs.query_dmabuf_formats && procs.query_dmabuf_modifiers) {
            EGLint num_formats = 0;
            if (procs.query_dmabuf_formats(egl.display(), 0, nullptr, &num_formats) == EGL_TRUE && num_formats > 0) {
                std::vector<EGLint> formats(static_cast<size_t>(num_formats));
                if (procs.query_dmabuf_formats(egl.display(), num_formats, formats.data(), &num_formats) == EGL_TRUE) {
                    formats.resize(static_cast<size_t>(num_formats));
                    for (const EGLint raw_fmt : formats) {
                        const auto drm_fmt = static_cast<uint32_t>(raw_fmt);
                        const bool can_render = is_renderable_dmabuf_format(drm_fmt, gl_exts);

                        EGLint num_mods = 0;
                        if (procs.query_dmabuf_modifiers(egl.display(), raw_fmt, 0, nullptr, nullptr, &num_mods) !=
                                EGL_TRUE ||
                            num_mods <= 0) {
                            const bool is_ext = !can_render && !find_pixel_format(drm_fmt);
                            if (is_ext && !allow_ext_oes) {
                                continue;
                            }
                            wlr_drm_format_set_add(&m_dmabuf_texture_formats, drm_fmt, DRM_FORMAT_MOD_INVALID);
                            if (is_ext) {
                                wlr_drm_format_set_add(&m_external_only_formats, drm_fmt, DRM_FORMAT_MOD_INVALID);
                            } else if (can_render) {
                                wlr_drm_format_set_add(&m_dmabuf_render_formats, drm_fmt, DRM_FORMAT_MOD_INVALID);
                            }
                            continue;
                        }

                        std::vector<EGLuint64KHR> mods(static_cast<size_t>(num_mods));
                        std::vector<EGLBoolean> ext_only(static_cast<size_t>(num_mods));
                        if (procs.query_dmabuf_modifiers(egl.display(), raw_fmt, num_mods, mods.data(), ext_only.data(),
                                                         &num_mods) != EGL_TRUE) {
                            continue;
                        }

                        bool any_non_external = false;
                        bool all_external = true;
                        for (int m = 0; m < num_mods; ++m) {
                            const auto idx = static_cast<size_t>(m);
                            const uint64_t mod = mods[idx];
                            const bool is_ext = ext_only[idx] == EGL_TRUE;
                            if (is_ext && !allow_ext_oes) {
                                continue;
                            }
                            wlr_drm_format_set_add(&m_dmabuf_texture_formats, drm_fmt, mod);
                            if (is_ext) {
                                wlr_drm_format_set_add(&m_external_only_formats, drm_fmt, mod);
                            } else {
                                any_non_external = true;
                                all_external = false;
                                if (can_render) {
                                    wlr_drm_format_set_add(&m_dmabuf_render_formats, drm_fmt, mod);
                                }
                            }
                        }

                        if (any_non_external || allow_ext_oes) {
                            wlr_drm_format_set_add(&m_dmabuf_texture_formats, drm_fmt, DRM_FORMAT_MOD_INVALID);
                            if (all_external) {
                                wlr_drm_format_set_add(&m_external_only_formats, drm_fmt, DRM_FORMAT_MOD_INVALID);
                            } else if (can_render) {
                                wlr_drm_format_set_add(&m_dmabuf_render_formats, drm_fmt, DRM_FORMAT_MOD_INVALID);
                            }
                        }
                    }
                }
            }
            return;
        }

        for (const auto& fmt : k_pixel_formats) {
            if (!pixel_format_supported(fmt, gl_exts)) {
                continue;
            }
            wlr_drm_format_set_add(&m_dmabuf_texture_formats, fmt.drm_format, DRM_FORMAT_MOD_INVALID);
            wlr_drm_format_set_add(&m_dmabuf_texture_formats, fmt.drm_format, DRM_FORMAT_MOD_LINEAR);
            wlr_drm_format_set_add(&m_dmabuf_render_formats, fmt.drm_format, DRM_FORMAT_MOD_INVALID);
            wlr_drm_format_set_add(&m_dmabuf_render_formats, fmt.drm_format, DRM_FORMAT_MOD_LINEAR);
        }
    }

    bool FormatTable::is_external_only(uint32_t drm_format, uint64_t modifier) const noexcept {
        return wlr_drm_format_set_has(&m_external_only_formats, drm_format, modifier);
    }

}
