#include "frost/render/texture.hpp"
#include "frost/log.hpp"
#include "frost/render/formats.hpp"
#include "frost/render/renderer.hpp"

#include <drm_fourcc.h>

#include <algorithm>
#include <cstdint>
#include <type_traits>
#include <utility>

namespace frost::render {

    static_assert(std::is_standard_layout_v<Texture>);

    namespace {

        void dmabuf_addon_destroy(wlr_addon* addon) {
            auto* db = wl_container_of(addon, static_cast<DmabufBuffer*>(nullptr), addon);
            db->destroy();
        }

        constexpr wlr_addon_interface k_dmabuf_addon_impl = {
            .name = "frost_render_dmabuf",
            .destroy = dmabuf_addon_destroy,
        };

        [[nodiscard]] DmabufBuffer* get_or_create_dmabuf_buffer(Renderer& renderer, wlr_buffer* buffer) {
            if (auto* existing = wlr_addon_find(&buffer->addons, &renderer, &k_dmabuf_addon_impl)) {
                return wl_container_of(existing, static_cast<DmabufBuffer*>(nullptr), addon);
            }

            wlr_dmabuf_attributes dmabuf{};
            const auto& egl = renderer.egl();
            if (egl.is_software() || !egl.gl_exts().oes_egl_image || !egl.procs().gl_egl_image_target_texture_2d ||
                !wlr_buffer_get_dmabuf(buffer, &dmabuf)) {
                return nullptr;
            }

            const bool ext_only = renderer.formats().is_external_only(dmabuf.format, dmabuf.modifier);
            if (ext_only && !renderer.shaders().has_tex_oes()) {
                return nullptr;
            }

            const auto guard = egl.make_current();
            if (!guard.is_valid()) {
                return nullptr;
            }

            EGLImageKHR image = egl.create_dmabuf_image(dmabuf);
            if (image == EGL_NO_IMAGE_KHR) {
                log_error("failed to create EGLImage for dmabuf format 0x{:x}", dmabuf.format);
                return nullptr;
            }

            auto bind_target = [&](GLenum target) -> GLuint {
                GLuint gl_tex = 0;
                glGenTextures(1, &gl_tex);
                glBindTexture(target, gl_tex);
                glTexParameteri(target, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
                glTexParameteri(target, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
                while (glGetError() != GL_NO_ERROR) {
                }
                egl.procs().gl_egl_image_target_texture_2d(target, image);
                const GLenum err = glGetError();
                glBindTexture(target, 0);
                if (err != GL_NO_ERROR) {
                    glDeleteTextures(1, &gl_tex);
                    return 0;
                }
                return gl_tex;
            };

            GLenum target = ext_only ? GL_TEXTURE_EXTERNAL_OES : GL_TEXTURE_2D;
            GLuint gl_tex = bind_target(target);
            if (gl_tex == 0 && target == GL_TEXTURE_2D && renderer.shaders().has_tex_oes()) {
                target = GL_TEXTURE_EXTERNAL_OES;
                gl_tex = bind_target(target);
            }

            if (gl_tex == 0) {
                log_error("glEGLImageTargetTexture2DOES failed for dmabuf format 0x{:x}", dmabuf.format);
                egl.destroy_image(image);
                return nullptr;
            }

            auto* db = new DmabufBuffer();
            db->renderer = &renderer;
            db->buffer = buffer;
            db->tex = gl_tex;
            db->target = target;
            db->image = image;
            db->drm_format = dmabuf.format;
            db->has_alpha = pixel_format_has_alpha(dmabuf.format);
            wlr_addon_init(&db->addon, &buffer->addons, &renderer, &k_dmabuf_addon_impl);
            renderer.track_dmabuf_buffer(db);
            return db;
        }

        bool impl_update_from_buffer(wlr_texture* wlr_tex, wlr_buffer* buffer, const pixman_region32_t* damage) {
            auto* tex = Texture::from_wlr(wlr_tex);
            if (!tex || !tex->renderer || tex->is_dmabuf || tex->target != GL_TEXTURE_2D) {
                return false;
            }
            if (std::cmp_not_equal(buffer->width, wlr_tex->width) ||
                std::cmp_not_equal(buffer->height, wlr_tex->height)) {
                return false;
            }

            if (damage && !pixman_region32_not_empty(const_cast<pixman_region32_t*>(damage))) {
                return true;
            }

            void* data = nullptr;
            uint32_t drm_fmt = 0;
            size_t stride = 0;
            if (!wlr_buffer_begin_data_ptr_access(buffer, WLR_BUFFER_DATA_PTR_ACCESS_READ, &data, &drm_fmt, &stride)) {
                return false;
            }
            if (drm_fmt != tex->drm_format) {
                wlr_buffer_end_data_ptr_access(buffer);
                return false;
            }

            const PixelFormat* fmt = find_pixel_format(drm_fmt);
            if (!fmt || fmt->bytes_per_pixel == 0 || (stride % fmt->bytes_per_pixel) != 0) {
                wlr_buffer_end_data_ptr_access(buffer);
                return false;
            }

            const auto guard = tex->renderer->egl().make_current();
            if (!guard.is_valid()) {
                wlr_buffer_end_data_ptr_access(buffer);
                return false;
            }

            glBindTexture(GL_TEXTURE_2D, tex->tex);
            glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
            glPixelStorei(GL_UNPACK_ROW_LENGTH, static_cast<GLint>(stride / fmt->bytes_per_pixel));

            if (damage && pixman_region32_not_empty(const_cast<pixman_region32_t*>(damage))) {
                int nrects = 0;
                const pixman_box32_t* rects =
                    pixman_region32_rectangles(const_cast<pixman_region32_t*>(damage), &nrects);
                for (int i = 0; i < nrects; ++i) {
                    const int x1 = std::clamp(rects[i].x1, 0, buffer->width);
                    const int y1 = std::clamp(rects[i].y1, 0, buffer->height);
                    const int x2 = std::clamp(rects[i].x2, x1, buffer->width);
                    const int y2 = std::clamp(rects[i].y2, y1, buffer->height);
                    const int rw = x2 - x1;
                    const int rh = y2 - y1;
                    if (rw <= 0 || rh <= 0) {
                        continue;
                    }
                    glPixelStorei(GL_UNPACK_SKIP_PIXELS, x1);
                    glPixelStorei(GL_UNPACK_SKIP_ROWS, y1);
                    glTexSubImage2D(GL_TEXTURE_2D, 0, x1, y1, rw, rh, fmt->gl_format, fmt->gl_type, data);
                }
            } else {
                glPixelStorei(GL_UNPACK_SKIP_PIXELS, 0);
                glPixelStorei(GL_UNPACK_SKIP_ROWS, 0);
                glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, buffer->width, buffer->height, fmt->gl_format, fmt->gl_type,
                                data);
            }

            glPixelStorei(GL_UNPACK_SKIP_PIXELS, 0);
            glPixelStorei(GL_UNPACK_SKIP_ROWS, 0);
            glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
            glBindTexture(GL_TEXTURE_2D, 0);

            wlr_buffer_end_data_ptr_access(buffer);
            return true;
        }

        bool impl_read_pixels(wlr_texture* wlr_tex, const wlr_texture_read_pixels_options* options) {
            auto* tex = Texture::from_wlr(wlr_tex);
            const GLuint gl_tex = tex ? tex->gl_tex() : 0;
            if (!tex || !tex->renderer || gl_tex == 0 || !options || !options->data) {
                return false;
            }
            const PixelFormat* fmt = find_pixel_format(options->format);
            if (!fmt || !pixel_format_read_supported(*fmt, tex->renderer->egl().gl_exts())) {
                return false;
            }
            if (fmt->bytes_per_pixel == 0 || (options->stride % fmt->bytes_per_pixel) != 0) {
                return false;
            }

            wlr_box src{};
            wlr_texture_read_pixels_options_get_src_box(options, wlr_tex, &src);
            if (src.width <= 0 || src.height <= 0) {
                return false;
            }

            const auto guard = tex->renderer->egl().make_current();
            if (!guard.is_valid()) {
                return false;
            }

            while (glGetError() != GL_NO_ERROR) {
            }

            GLuint fbo = 0;
            GLuint tmp_tex = 0;
            glGenFramebuffers(1, &fbo);
            tex->renderer->bind_fbo(fbo);

            const bool format_direct_compatible = (tex->target == GL_TEXTURE_2D) &&
                                                  (tex->drm_format == options->format) &&
                                                  (tex->has_alpha || !fmt->has_alpha);
            if (format_direct_compatible) {
                glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, gl_tex, 0);
            }

            const bool direct_ok =
                format_direct_compatible && (glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);

            if (!direct_ok) {
                while (glGetError() != GL_NO_ERROR) {
                }
                const GLint fbo_internal = fmt->requires_bgra_ext ? GL_RGBA8 : fmt->gl_internal_format;
                const GLenum fbo_fmt = fmt->requires_bgra_ext ? GL_RGBA : fmt->gl_format;
                glGenTextures(1, &tmp_tex);
                glBindTexture(GL_TEXTURE_2D, tmp_tex);
                glTexImage2D(GL_TEXTURE_2D, 0, fbo_internal, src.width, src.height, 0, fbo_fmt, fmt->gl_type, nullptr);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
                glBindTexture(GL_TEXTURE_2D, 0);
                glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tmp_tex, 0);
                if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
                    tex->renderer->bind_fbo(0);
                    glDeleteFramebuffers(1, &fbo);
                    glDeleteTextures(1, &tmp_tex);
                    return false;
                }

                const auto& prog = (tex->target == GL_TEXTURE_EXTERNAL_OES) ? tex->renderer->shaders().tex_oes()
                                                                            : tex->renderer->shaders().tex_2d();
                if (prog.program == 0) {
                    tex->renderer->bind_fbo(0);
                    glDeleteFramebuffers(1, &fbo);
                    glDeleteTextures(1, &tmp_tex);
                    return false;
                }

                tex->renderer->set_viewport(src.width, src.height);
                tex->renderer->set_scissor(false);
                tex->renderer->set_blend(false);
                tex->renderer->use_program(prog.program);
                tex->renderer->bind_vao(tex->renderer->quad_vao());

                const float proj[9] = {2.0f, 0.0f, 0.0f, 0.0f, 2.0f, 0.0f, -1.0f, -1.0f, 1.0f};
                const float inv_w = 1.0f / static_cast<float>(wlr_tex->width);
                const float inv_h = 1.0f / static_cast<float>(wlr_tex->height);
                const float tex_proj[9] = {
                    static_cast<float>(src.width) * inv_w,
                    0.0f,
                    0.0f,
                    0.0f,
                    static_cast<float>(src.height) * inv_h,
                    0.0f,
                    static_cast<float>(src.x) * inv_w,
                    static_cast<float>(src.y) * inv_h,
                    1.0f,
                };
                glUniformMatrix3fv(prog.u_proj, 1, GL_FALSE, proj);
                glUniformMatrix3fv(prog.u_tex_proj, 1, GL_FALSE, tex_proj);
                glUniform1i(prog.u_tex, 0);
                glUniform1f(prog.u_alpha, 1.0f);
                glUniform1i(prog.u_has_alpha, tex->has_alpha ? 1 : 0);
                glUniform1i(prog.u_tf, 0);
                glUniform1i(prog.u_has_color_matrix, 0);
                glUniform1f(prog.u_luminance_mult, 1.0f);
                glUniform1i(prog.u_encode_output, 0);
                glUniform1f(prog.u_round_radius, 0.0f);

                glActiveTexture(GL_TEXTURE0);
                glBindTexture(tex->target, gl_tex);
                glTexParameteri(tex->target, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
                glTexParameteri(tex->target, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
                glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
                glBindTexture(tex->target, 0);
            }

            void* dst_ptr = wlr_texture_read_pixel_options_get_data(options);
            glPixelStorei(GL_PACK_ALIGNMENT, 1);
            glPixelStorei(GL_PACK_ROW_LENGTH, static_cast<GLint>(options->stride / fmt->bytes_per_pixel));
            glReadPixels(direct_ok ? src.x : 0, direct_ok ? src.y : 0, src.width, src.height, fmt->gl_format,
                         fmt->gl_type, dst_ptr);
            glPixelStorei(GL_PACK_ROW_LENGTH, 0);

            tex->renderer->bind_fbo(0);
            glDeleteFramebuffers(1, &fbo);
            if (tmp_tex != 0) {
                glDeleteTextures(1, &tmp_tex);
            }
            return glGetError() == GL_NO_ERROR;
        }

        uint32_t impl_preferred_read_format(wlr_texture* wlr_tex) {
            auto* tex = Texture::from_wlr(wlr_tex);
            if (tex && tex->renderer && tex->renderer->egl().gl_exts().ext_read_format_bgra) {
                return DRM_FORMAT_ARGB8888;
            }
            return DRM_FORMAT_ABGR8888;
        }

        void impl_destroy(wlr_texture* wlr_tex) {
            auto* tex = Texture::from_wlr(wlr_tex);
            if (!tex) {
                return;
            }
            tex->destroy();
        }

        constexpr wlr_texture_impl k_texture_impl = {
            .update_from_buffer = impl_update_from_buffer,
            .read_pixels = impl_read_pixels,
            .preferred_read_format = impl_preferred_read_format,
            .destroy = impl_destroy,
        };

    }

    bool DmabufBuffer::ensure_color(wlr_color_encoding encoding, wlr_color_range range) {
        if (!buffer || !renderer || tex == 0) {
            return true;
        }
        if (encoding == cached_encoding && range == cached_range) {
            return true;
        }
        wlr_dmabuf_attributes dmabuf{};
        if (!wlr_buffer_get_dmabuf(buffer, &dmabuf)) {
            return true;
        }

        const auto& egl = renderer->egl();
        EGLImageKHR next_img = egl.create_dmabuf_image(dmabuf, encoding, range);
        if (next_img == EGL_NO_IMAGE_KHR) {
            cached_encoding = encoding;
            cached_range = range;
            return false;
        }

        while (glGetError() != GL_NO_ERROR) {
        }
        glBindTexture(target, tex);
        egl.procs().gl_egl_image_target_texture_2d(target, next_img);
        const GLenum bind_err = glGetError();
        glBindTexture(target, 0);
        if (bind_err != GL_NO_ERROR) {
            egl.destroy_image(next_img);
            cached_encoding = encoding;
            cached_range = range;
            return false;
        }

        egl.destroy_image(image);
        image = next_img;
        cached_encoding = encoding;
        cached_range = range;
        return true;
    }

    void DmabufBuffer::destroy() noexcept {
        wlr_addon_finish(&addon);
        buffer = nullptr;
        if (renderer) {
            if (tex != 0) {
                const auto guard = renderer->egl().make_current();
                if (guard.is_valid()) {
                    glDeleteTextures(1, &tex);
                }
            }
            if (image != EGL_NO_IMAGE_KHR) {
                renderer->egl().destroy_image(image);
            }
            renderer->untrack_dmabuf_buffer(this);
            renderer = nullptr;
        }
        tex = 0;
        image = EGL_NO_IMAGE_KHR;
        delete this;
    }

    Texture* Texture::from_wlr(wlr_texture* wlr_tex) noexcept {
        if (!wlr_tex || wlr_tex->impl != &k_texture_impl) {
            return nullptr;
        }
        return reinterpret_cast<Texture*>(wlr_tex);
    }

    Texture* Texture::create_from_buffer(Renderer& renderer, wlr_buffer* buffer) {
        if (!buffer || buffer->width <= 0 || buffer->height <= 0) {
            return nullptr;
        }

        if (DmabufBuffer* cached = get_or_create_dmabuf_buffer(renderer, buffer)) {
            auto* tex = new Texture();
            wlr_texture_init(&tex->base, renderer.raw(), &k_texture_impl, static_cast<uint32_t>(buffer->width),
                             static_cast<uint32_t>(buffer->height));
            tex->renderer = &renderer;
            tex->dmabuf = cached;
            tex->locked_buffer = wlr_buffer_lock(buffer);
            tex->target = cached->target;
            tex->drm_format = cached->drm_format;
            tex->has_alpha = cached->has_alpha;
            tex->is_dmabuf = true;
            renderer.track_texture(tex);
            return tex;
        }

        void* data = nullptr;
        uint32_t drm_fmt = 0;
        size_t stride = 0;
        if (!wlr_buffer_begin_data_ptr_access(buffer, WLR_BUFFER_DATA_PTR_ACCESS_READ, &data, &drm_fmt, &stride)) {
            return nullptr;
        }

        const PixelFormat* fmt = find_pixel_format(drm_fmt);
        if (!fmt || !pixel_format_supported(*fmt, renderer.egl().gl_exts()) || fmt->bytes_per_pixel == 0 ||
            (stride % fmt->bytes_per_pixel) != 0) {
            wlr_buffer_end_data_ptr_access(buffer);
            log_error("unsupported shm buffer format 0x{:x}", drm_fmt);
            return nullptr;
        }

        const auto guard = renderer.egl().make_current();
        if (!guard.is_valid()) {
            wlr_buffer_end_data_ptr_access(buffer);
            return nullptr;
        }

        auto* tex = new Texture();
        wlr_texture_init(&tex->base, renderer.raw(), &k_texture_impl, static_cast<uint32_t>(buffer->width),
                         static_cast<uint32_t>(buffer->height));
        tex->renderer = &renderer;
        tex->drm_format = drm_fmt;
        tex->has_alpha = fmt->has_alpha;
        tex->target = GL_TEXTURE_2D;
        tex->is_dmabuf = false;

        glGenTextures(1, &tex->tex);
        glBindTexture(GL_TEXTURE_2D, tex->tex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, static_cast<GLint>(stride / fmt->bytes_per_pixel));
        while (glGetError() != GL_NO_ERROR) {
        }
        glTexImage2D(GL_TEXTURE_2D, 0, fmt->gl_internal_format, buffer->width, buffer->height, 0, fmt->gl_format,
                     fmt->gl_type, data);
        const GLenum upload_err = glGetError();
        glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
        glBindTexture(GL_TEXTURE_2D, 0);

        wlr_buffer_end_data_ptr_access(buffer);
        if (upload_err != GL_NO_ERROR) {
            log_error("glTexImage2D failed for shm format 0x{:x} (0x{:x})", drm_fmt, static_cast<unsigned>(upload_err));
            glDeleteTextures(1, &tex->tex);
            delete tex;
            return nullptr;
        }
        renderer.track_texture(tex);
        return tex;
    }

    bool Texture::ensure_dmabuf_color(wlr_color_encoding encoding, wlr_color_range range) {
        if (!is_dmabuf || !dmabuf) {
            return true;
        }
        return dmabuf->ensure_color(encoding, range);
    }

    void Texture::destroy_gl() noexcept {
        if (!renderer || is_dmabuf) {
            return;
        }
        if (tex != 0) {
            const auto guard = renderer->egl().make_current();
            if (guard.is_valid()) {
                glDeleteTextures(1, &tex);
            }
            tex = 0;
        }
    }

    void Texture::destroy() noexcept {
        destroy_gl();
        dmabuf = nullptr;
        if (renderer) {
            renderer->untrack_texture(this);
            renderer = nullptr;
        }
        if (wlr_buffer* buf = locked_buffer) {
            locked_buffer = nullptr;
            wlr_buffer_unlock(buf);
        }
        delete this;
    }

}
