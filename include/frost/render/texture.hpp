#pragma once

#include "frost/render/egl.hpp"
#include "frost/wlroots.hpp"

#include <cstdint>

namespace frost::render {

    class Renderer;

    struct Texture {
        wlr_texture base{};
        Renderer* renderer = nullptr;
        wlr_buffer* buffer = nullptr;
        wlr_addon buffer_addon{};
        bool has_addon = false;

        GLuint tex = 0;
        GLenum target = GL_TEXTURE_2D;
        EGLImageKHR image = EGL_NO_IMAGE_KHR;
        uint32_t drm_format = 0;
        bool has_alpha = true;
        bool is_dmabuf = false;
        uint32_t ref_count = 0;

        wlr_color_encoding cached_encoding = WLR_COLOR_ENCODING_NONE;
        wlr_color_range cached_range = WLR_COLOR_RANGE_NONE;

        static Texture* from_wlr(wlr_texture* wlr_tex) noexcept;
        static Texture* create_from_buffer(Renderer& renderer, wlr_buffer* buffer);

        bool ensure_dmabuf_color(wlr_color_encoding encoding, wlr_color_range range);
        void destroy_gl() noexcept;
        void release_ref() noexcept;
    };

}
