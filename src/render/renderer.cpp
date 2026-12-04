#include "frost/render/renderer.hpp"
#include "frost/log.hpp"
#include "frost/render/pass.hpp"
#include "frost/render/texture.hpp"

namespace frost::render {

    namespace {

        struct RenderTimer {
            wlr_render_timer base{};
        };
        static_assert(std::is_standard_layout_v<RenderTimer>);

        int timer_get_duration_ns(wlr_render_timer* /*timer*/) {
            return -1;
        }

        void timer_destroy(wlr_render_timer* wlr_timer) {
            auto* timer = reinterpret_cast<RenderTimer*>(wlr_timer);
            delete timer;
        }

        constexpr wlr_render_timer_impl k_timer_impl = {
            .get_duration_ns = timer_get_duration_ns,
            .destroy = timer_destroy,
        };

        void target_addon_destroy(wlr_addon* addon) {
            auto* target = wl_container_of(addon, static_cast<RenderTarget*>(nullptr), addon);
            target->destroy();
        }

        constexpr wlr_addon_interface k_target_addon_impl = {
            .name = "frost_render_target",
            .destroy = target_addon_destroy,
        };

    }

    bool RenderTarget::ensure_linear_fbo() {
        if (linear_fbo != 0) {
            return true;
        }
        if (!renderer || width <= 0 || height <= 0) {
            return false;
        }

        const auto& gl_exts = renderer->egl().gl_exts();
        if (!gl_exts.ext_color_buffer_float && !gl_exts.ext_color_buffer_half_float) {
            return false;
        }

        GLuint ltex = 0;
        GLuint lfbo = 0;
        glGenTextures(1, &ltex);
        glBindTexture(GL_TEXTURE_2D, ltex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, width, height, 0, GL_RGBA, GL_HALF_FLOAT, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glBindTexture(GL_TEXTURE_2D, 0);

        glGenFramebuffers(1, &lfbo);
        renderer->bind_fbo(lfbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, ltex, 0);
        const GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
        if (status != GL_FRAMEBUFFER_COMPLETE) {
            renderer->bind_fbo(0);
            glDeleteFramebuffers(1, &lfbo);
            glDeleteTextures(1, &ltex);
            return false;
        }

        renderer->bind_fbo(0);

        linear_fbo = lfbo;
        linear_tex = ltex;
        return true;
    }

    void RenderTarget::release_linear_fbo() noexcept {
        if (linear_fbo == 0 && linear_tex == 0) {
            return;
        }
        if (renderer) {
            if (renderer->gl_state().fbo == linear_fbo && linear_fbo != 0) {
                renderer->bind_fbo(0);
            }
            if (linear_fbo != 0) {
                glDeleteFramebuffers(1, &linear_fbo);
            }
            if (linear_tex != 0) {
                glDeleteTextures(1, &linear_tex);
            }
        }
        linear_fbo = 0;
        linear_tex = 0;
    }

    void RenderTarget::destroy() noexcept {
        wlr_addon_finish(&addon);
        if (renderer) {
            const auto guard = renderer->egl().make_current();
            if (guard.is_valid()) {
                if ((renderer->gl_state().fbo == fbo && fbo != 0) ||
                    (renderer->gl_state().fbo == linear_fbo && linear_fbo != 0)) {
                    renderer->bind_fbo(0);
                }
                if (linear_fbo != 0) {
                    glDeleteFramebuffers(1, &linear_fbo);
                }
                if (linear_tex != 0) {
                    glDeleteTextures(1, &linear_tex);
                }
                if (fbo != 0) {
                    glDeleteFramebuffers(1, &fbo);
                }
                if (rbo != 0) {
                    glDeleteRenderbuffers(1, &rbo);
                }
                if (tex != 0) {
                    glDeleteTextures(1, &tex);
                }
            }
            if (image != EGL_NO_IMAGE_KHR) {
                renderer->egl().destroy_image(image);
            }
            renderer->untrack_target(this);
            renderer = nullptr;
        }
        linear_fbo = 0;
        linear_tex = 0;
        fbo = 0;
        rbo = 0;
        tex = 0;
        image = EGL_NO_IMAGE_KHR;
        delete this;
    }

    wlr_renderer* Renderer::create(wlr_backend* backend) {
        auto* self = new Renderer();
        if (!self->init(backend)) {
            delete self;
            return nullptr;
        }
        return self->raw();
    }

    Renderer* Renderer::from_wlr(wlr_renderer* wlr_r) noexcept {
        if (!wlr_r) {
            return nullptr;
        }
        auto* adapter = reinterpret_cast<WlrAdapter*>(wlr_r);
        return adapter->owner;
    }

    Renderer::~Renderer() {
        while (!m_textures.empty()) {
            Texture* tex = m_textures.back();
            m_textures.pop_back();
            tex->destroy_gl();
            tex->dmabuf = nullptr;
            tex->renderer = nullptr;
        }

        while (!m_dmabuf_buffers.empty()) {
            DmabufBuffer* db = m_dmabuf_buffers.back();
            db->destroy();
        }

        while (!m_targets.empty()) {
            RenderTarget* target = m_targets.back();
            target->destroy();
        }

        if (m_egl.display() != EGL_NO_DISPLAY && m_egl.context() != EGL_NO_CONTEXT) {
            const auto guard = m_egl.make_current();
            if (guard.is_valid()) {
                m_color_luts.clear();
                m_shaders.destroy();
                if (m_quad_vao != 0) {
                    glDeleteVertexArrays(1, &m_quad_vao);
                    m_quad_vao = 0;
                }
            }
        }
    }

    bool Renderer::init(wlr_backend* backend) {
        const int backend_drm_fd = backend ? wlr_backend_get_drm_fd(backend) : -1;
        if (!m_egl.init(backend_drm_fd)) {
            return false;
        }

        {
            const auto guard = m_egl.make_current();
            if (!guard.is_valid()) {
                log_error("failed to bind EGL context for shader initialization");
                return false;
            }
            if (!m_shaders.init(m_egl.gl_exts())) {
                return false;
            }
            glGenVertexArrays(1, &m_quad_vao);
            glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
        }

        m_formats.init(m_egl, m_shaders.has_tex_oes());

        static constexpr wlr_renderer_impl k_renderer_impl = {
            .get_texture_formats = &Renderer::impl_get_texture_formats,
            .get_render_formats = &Renderer::impl_get_render_formats,
            .destroy = &Renderer::impl_destroy,
            .get_drm_fd = &Renderer::impl_get_drm_fd,
            .texture_from_buffer = &Renderer::impl_texture_from_buffer,
            .begin_buffer_pass = &Renderer::impl_begin_buffer_pass,
            .render_timer_create = &Renderer::impl_render_timer_create,
        };

        uint32_t render_caps = WLR_BUFFER_CAP_DATA_PTR;
        if (m_formats.dmabuf_render_formats()->len > 0 && !m_egl.is_software()) {
            render_caps |= WLR_BUFFER_CAP_DMABUF;
        }

        m_adapter.owner = this;
        wlr_renderer_init(&m_adapter.base, &k_renderer_impl, render_caps);

        if (m_egl.egl_exts().dmabuf_import) {
            m_adapter.base.color_encodings =
                WLR_COLOR_ENCODING_BT601 | WLR_COLOR_ENCODING_BT709 | WLR_COLOR_ENCODING_BT2020;
        }
        m_adapter.base.features.input_color_transform = true;
        m_adapter.base.features.output_color_transform =
            (m_egl.gl_exts().ext_color_buffer_float || m_egl.gl_exts().ext_color_buffer_half_float) &&
            m_shaders.output_encode().program != 0;
        const auto& procs = m_egl.procs();
        m_adapter.base.features.timeline = m_egl.egl_exts().fence_sync && m_egl.egl_exts().native_fence_sync &&
                                           m_egl.egl_exts().wait_sync && procs.create_sync && procs.destroy_sync &&
                                           procs.wait_sync && procs.dup_native_fence_fd && m_egl.drm_fd() >= 0 &&
                                           !m_egl.is_software();

        return true;
    }

    RenderTarget* Renderer::get_or_create_target(wlr_buffer* buffer) {
        if (!buffer || buffer->width <= 0 || buffer->height <= 0) {
            return nullptr;
        }

        if (auto* existing = wlr_addon_find(&buffer->addons, this, &k_target_addon_impl)) {
            return wl_container_of(existing, static_cast<RenderTarget*>(nullptr), addon);
        }

        const auto guard = m_egl.make_current();
        if (!guard.is_valid()) {
            return nullptr;
        }

        wlr_dmabuf_attributes dmabuf{};
        if (wlr_buffer_get_dmabuf(buffer, &dmabuf) && !m_egl.is_software() && m_egl.gl_exts().oes_egl_image &&
            m_egl.procs().gl_egl_image_target_renderbuffer_storage) {
            EGLImageKHR image = m_egl.create_dmabuf_image(dmabuf);
            if (image == EGL_NO_IMAGE_KHR) {
                log_error("failed to create EGLImage for render target dmabuf format 0x{:x}", dmabuf.format);
                return nullptr;
            }

            GLuint rbo = 0;
            GLuint fbo = 0;
            glGenRenderbuffers(1, &rbo);
            glBindRenderbuffer(GL_RENDERBUFFER, rbo);
            m_egl.procs().gl_egl_image_target_renderbuffer_storage(GL_RENDERBUFFER, image);
            glBindRenderbuffer(GL_RENDERBUFFER, 0);

            glGenFramebuffers(1, &fbo);
            bind_fbo(fbo);
            glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, rbo);
            const GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
            bind_fbo(0);

            if (status != GL_FRAMEBUFFER_COMPLETE) {
                log_error("incomplete dmabuf framebuffer (0x{:x})", static_cast<unsigned>(status));
                glDeleteFramebuffers(1, &fbo);
                glDeleteRenderbuffers(1, &rbo);
                m_egl.destroy_image(image);
                return nullptr;
            }

            auto* target = new RenderTarget();
            target->renderer = this;
            target->buffer = buffer;
            target->fbo = fbo;
            target->rbo = rbo;
            target->image = image;
            target->drm_format = dmabuf.format;
            target->width = buffer->width;
            target->height = buffer->height;
            target->is_shm_backing = false;

            wlr_addon_init(&target->addon, &buffer->addons, this, &k_target_addon_impl);
            m_targets.push_back(target);
            return target;
        }

        void* data = nullptr;
        uint32_t drm_fmt = 0;
        size_t stride = 0;
        if (!wlr_buffer_begin_data_ptr_access(buffer, WLR_BUFFER_DATA_PTR_ACCESS_WRITE, &data, &drm_fmt, &stride)) {
            return nullptr;
        }

        const PixelFormat* fmt = find_pixel_format(drm_fmt);
        if (!fmt || !pixel_format_read_supported(*fmt, m_egl.gl_exts()) || fmt->bytes_per_pixel == 0 ||
            (stride % fmt->bytes_per_pixel) != 0) {
            wlr_buffer_end_data_ptr_access(buffer);
            log_error("unsupported data_ptr render target format 0x{:x}", drm_fmt);
            return nullptr;
        }

        const GLint fbo_internal = fmt->requires_bgra_ext ? GL_RGBA8 : fmt->gl_internal_format;
        const GLenum fbo_fmt = fmt->requires_bgra_ext ? GL_RGBA : fmt->gl_format;

        GLuint tex = 0;
        GLuint fbo = 0;
        glGenTextures(1, &tex);
        glBindTexture(GL_TEXTURE_2D, tex);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, static_cast<GLint>(stride / fmt->bytes_per_pixel));
        void* read_data = nullptr;
        uint32_t read_fmt = 0;
        size_t read_stride = 0;
        wlr_buffer_end_data_ptr_access(buffer);
        if (wlr_buffer_begin_data_ptr_access(buffer, WLR_BUFFER_DATA_PTR_ACCESS_READ, &read_data, &read_fmt,
                                             &read_stride) &&
            read_fmt == drm_fmt && read_stride == stride) {
            if (fmt->requires_bgra_ext) {
                const auto w = static_cast<size_t>(buffer->width);
                const auto h = static_cast<size_t>(buffer->height);
                std::vector<uint8_t> rgba(w * h * 4);
                const auto* src_bytes = static_cast<const uint8_t*>(read_data);
                for (size_t row = 0; row < h; ++row) {
                    const uint8_t* srow = src_bytes + (row * read_stride);
                    uint8_t* drow = rgba.data() + (row * w * 4);
                    for (size_t col = 0; col < w; ++col) {
                        drow[(col * 4) + 0] = srow[(col * 4) + 2];
                        drow[(col * 4) + 1] = srow[(col * 4) + 1];
                        drow[(col * 4) + 2] = srow[(col * 4) + 0];
                        drow[(col * 4) + 3] = srow[(col * 4) + 3];
                    }
                }
                glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
                glTexImage2D(GL_TEXTURE_2D, 0, fbo_internal, buffer->width, buffer->height, 0, fbo_fmt, fmt->gl_type,
                             rgba.data());
            } else {
                glTexImage2D(GL_TEXTURE_2D, 0, fbo_internal, buffer->width, buffer->height, 0, fbo_fmt, fmt->gl_type,
                             read_data);
            }
            wlr_buffer_end_data_ptr_access(buffer);
        } else {
            if (read_data) {
                wlr_buffer_end_data_ptr_access(buffer);
            }
            glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
            glTexImage2D(GL_TEXTURE_2D, 0, fbo_internal, buffer->width, buffer->height, 0, fbo_fmt, fmt->gl_type,
                         nullptr);
        }
        glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glBindTexture(GL_TEXTURE_2D, 0);

        glGenFramebuffers(1, &fbo);
        bind_fbo(fbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
        const GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
        bind_fbo(0);

        if (status != GL_FRAMEBUFFER_COMPLETE) {
            log_error("incomplete shm backing framebuffer (0x{:x})", static_cast<unsigned>(status));
            glDeleteFramebuffers(1, &fbo);
            glDeleteTextures(1, &tex);
            return nullptr;
        }

        auto* target = new RenderTarget();
        target->renderer = this;
        target->buffer = buffer;
        target->fbo = fbo;
        target->tex = tex;
        target->drm_format = drm_fmt;
        target->width = buffer->width;
        target->height = buffer->height;
        target->is_shm_backing = true;

        wlr_addon_init(&target->addon, &buffer->addons, this, &k_target_addon_impl);
        m_targets.push_back(target);
        return target;
    }

    void Renderer::track_texture(Texture* tex) {
        m_textures.push_back(tex);
    }

    void Renderer::untrack_texture(Texture* tex) noexcept {
        std::erase(m_textures, tex);
    }

    void Renderer::track_dmabuf_buffer(DmabufBuffer* db) {
        m_dmabuf_buffers.push_back(db);
    }

    void Renderer::untrack_dmabuf_buffer(DmabufBuffer* db) noexcept {
        std::erase(m_dmabuf_buffers, db);
    }

    void Renderer::untrack_target(RenderTarget* target) noexcept {
        std::erase(m_targets, target);
    }

    void Renderer::bind_fbo(GLuint fbo) noexcept {
        if (m_gl_state.fbo != fbo) {
            glBindFramebuffer(GL_FRAMEBUFFER, fbo);
            m_gl_state.fbo = fbo;
        }
    }

    void Renderer::use_program(GLuint program) noexcept {
        if (m_gl_state.program != program) {
            glUseProgram(program);
            m_gl_state.program = program;
        }
    }

    void Renderer::bind_vao(GLuint vao) noexcept {
        if (m_gl_state.vao != vao) {
            glBindVertexArray(vao);
            m_gl_state.vao = vao;
        }
    }

    void Renderer::set_blend(bool enabled) noexcept {
        if (m_gl_state.blend_enabled != enabled) {
            if (enabled) {
                glEnable(GL_BLEND);
            } else {
                glDisable(GL_BLEND);
            }
            m_gl_state.blend_enabled = enabled;
        }
    }

    void Renderer::set_scissor(bool enabled) noexcept {
        if (m_gl_state.scissor_enabled != enabled) {
            if (enabled) {
                glEnable(GL_SCISSOR_TEST);
            } else {
                glDisable(GL_SCISSOR_TEST);
            }
            m_gl_state.scissor_enabled = enabled;
        }
    }

    void Renderer::set_viewport(int w, int h) noexcept {
        if (m_gl_state.viewport_w != w || m_gl_state.viewport_h != h) {
            glViewport(0, 0, w, h);
            m_gl_state.viewport_w = w;
            m_gl_state.viewport_h = h;
        }
    }

    void Renderer::check_gpu_reset() noexcept {
        if (m_egl.procs().gl_get_graphics_reset_status) {
            const GLenum status = m_egl.procs().gl_get_graphics_reset_status();
            if (status != GL_NO_ERROR) {
                log_error("GPU reset detected (0x{:x})", static_cast<unsigned>(status));
                wl_signal_emit_mutable(&m_adapter.base.events.lost, nullptr);
            }
        }
    }

    const wlr_drm_format_set* Renderer::impl_get_texture_formats(wlr_renderer* r, uint32_t buffer_caps) {
        auto* self = from_wlr(r);
        if ((buffer_caps & WLR_BUFFER_CAP_DMABUF) != 0) {
            if (self->m_egl.is_software() || self->m_formats.dmabuf_texture_formats()->len == 0) {
                return nullptr;
            }
            return self->m_formats.dmabuf_texture_formats();
        }
        if ((buffer_caps & WLR_BUFFER_CAP_DATA_PTR) != 0) {
            return self->m_formats.shm_texture_formats();
        }
        return nullptr;
    }

    const wlr_drm_format_set* Renderer::impl_get_render_formats(wlr_renderer* r) {
        auto* self = from_wlr(r);
        if ((self->m_adapter.base.render_buffer_caps & WLR_BUFFER_CAP_DMABUF) != 0) {
            return self->m_formats.dmabuf_render_formats();
        }
        return self->m_formats.shm_render_formats();
    }

    void Renderer::impl_destroy(wlr_renderer* r) {
        auto* self = from_wlr(r);
        delete self;
    }

    int Renderer::impl_get_drm_fd(wlr_renderer* r) {
        auto* self = from_wlr(r);
        return self->m_egl.is_software() ? -1 : self->m_egl.drm_fd();
    }

    wlr_texture* Renderer::impl_texture_from_buffer(wlr_renderer* r, wlr_buffer* buffer) {
        auto* self = from_wlr(r);
        auto* tex = Texture::create_from_buffer(*self, buffer);
        return tex ? &tex->base : nullptr;
    }

    wlr_render_pass* Renderer::impl_begin_buffer_pass(wlr_renderer* r, wlr_buffer* buffer,
                                                      const wlr_buffer_pass_options* options) {
        auto* self = from_wlr(r);
        auto* pass = Pass::begin(*self, buffer, options);
        return pass ? &pass->base : nullptr;
    }

    wlr_render_timer* Renderer::impl_render_timer_create(wlr_renderer* /*r*/) {
        auto* timer = new RenderTimer();
        timer->base.impl = &k_timer_impl;
        return &timer->base;
    }

}
