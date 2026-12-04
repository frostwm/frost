#pragma once

#include "frost/render/color.hpp"
#include "frost/render/egl.hpp"
#include "frost/render/formats.hpp"
#include "frost/render/shader.hpp"
#include "frost/wlroots.hpp"

#include <cstdint>
#include <type_traits>
#include <vector>

namespace frost::render {

    class Renderer;
    struct DmabufBuffer;
    struct Texture;

    struct RenderTarget {
        Renderer* renderer = nullptr;
        wlr_buffer* buffer = nullptr;
        wlr_addon addon{};

        GLuint fbo = 0;
        GLuint rbo = 0;
        GLuint tex = 0;
        GLuint linear_fbo = 0;
        GLuint linear_tex = 0;
        EGLImageKHR image = EGL_NO_IMAGE_KHR;
        uint32_t drm_format = 0;
        int width = 0;
        int height = 0;
        bool is_shm_backing = false;

        [[nodiscard]] bool ensure_linear_fbo();
        void release_linear_fbo() noexcept;
        void destroy() noexcept;
    };

    struct GlState {
        GLuint fbo = 0;
        GLuint program = 0;
        GLuint vao = 0;
        bool blend_enabled = false;
        bool scissor_enabled = false;
        int viewport_w = 0;
        int viewport_h = 0;
    };

    class Renderer {
    public:
        Renderer(const Renderer&) = delete;
        Renderer& operator=(const Renderer&) = delete;
        Renderer(Renderer&&) = delete;
        Renderer& operator=(Renderer&&) = delete;

        [[nodiscard]] static wlr_renderer* create(wlr_backend* backend);
        [[nodiscard]] static Renderer* from_wlr(wlr_renderer* wlr_r) noexcept;

        [[nodiscard]] wlr_renderer* raw() noexcept { return &m_adapter.base; }
        [[nodiscard]] const Egl& egl() const noexcept { return m_egl; }
        [[nodiscard]] const FormatTable& formats() const noexcept { return m_formats; }
        [[nodiscard]] const ShaderCache& shaders() const noexcept { return m_shaders; }
        [[nodiscard]] ColorLutCache& color_luts() noexcept { return m_color_luts; }
        [[nodiscard]] GLuint quad_vao() const noexcept { return m_quad_vao; }
        [[nodiscard]] GlState& gl_state() noexcept { return m_gl_state; }

        [[nodiscard]] RenderTarget* get_or_create_target(wlr_buffer* buffer);
        void track_texture(Texture* tex);
        void untrack_texture(Texture* tex) noexcept;
        void track_dmabuf_buffer(DmabufBuffer* db);
        void untrack_dmabuf_buffer(DmabufBuffer* db) noexcept;
        void untrack_target(RenderTarget* target) noexcept;

        void bind_fbo(GLuint fbo) noexcept;
        void use_program(GLuint program) noexcept;
        void bind_vao(GLuint vao) noexcept;
        void set_blend(bool enabled) noexcept;
        void set_scissor(bool enabled) noexcept;
        void set_viewport(int w, int h) noexcept;
        void check_gpu_reset() noexcept;

    private:
        Renderer() = default;
        ~Renderer();

        bool init(wlr_backend* backend);

        static const wlr_drm_format_set* impl_get_texture_formats(wlr_renderer* r, uint32_t buffer_caps);
        static const wlr_drm_format_set* impl_get_render_formats(wlr_renderer* r);
        static void impl_destroy(wlr_renderer* r);
        static int impl_get_drm_fd(wlr_renderer* r);
        static wlr_texture* impl_texture_from_buffer(wlr_renderer* r, wlr_buffer* buffer);
        static wlr_render_pass* impl_begin_buffer_pass(wlr_renderer* r, wlr_buffer* buffer,
                                                       const wlr_buffer_pass_options* options);
        static wlr_render_timer* impl_render_timer_create(wlr_renderer* r);

        struct WlrAdapter {
            wlr_renderer base{};
            Renderer* owner = nullptr;
        };
        static_assert(std::is_standard_layout_v<WlrAdapter>);

        WlrAdapter m_adapter{};
        Egl m_egl;
        FormatTable m_formats;
        ShaderCache m_shaders;
        ColorLutCache m_color_luts;
        GlState m_gl_state{};
        GLuint m_quad_vao = 0;

        std::vector<Texture*> m_textures;
        std::vector<DmabufBuffer*> m_dmabuf_buffers;
        std::vector<RenderTarget*> m_targets;
    };

}
