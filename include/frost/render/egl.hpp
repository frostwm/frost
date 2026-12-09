#pragma once

#include "frost/wlroots.hpp"

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>
#include <GLES2/gl2ext.h>

namespace frost::render {

    struct EglExtensions {
        bool image_base = false;
        bool dmabuf_import = false;
        bool dmabuf_import_modifiers = false;
        bool no_config_context = false;
        bool surfaceless_context = false;
        bool context_priority = false;
        bool create_context_robustness = false;
        bool native_fence_sync = false;
        bool wait_sync = false;
        bool fence_sync = false;
    };

    struct EglProcs {
        PFNEGLGETPLATFORMDISPLAYEXTPROC get_platform_display = nullptr;
        PFNEGLQUERYDEVICESEXTPROC query_devices = nullptr;
        PFNEGLQUERYDEVICESTRINGEXTPROC query_device_string = nullptr;
        PFNEGLCREATEIMAGEKHRPROC create_image = nullptr;
        PFNEGLDESTROYIMAGEKHRPROC destroy_image = nullptr;
        PFNEGLQUERYDMABUFFORMATSEXTPROC query_dmabuf_formats = nullptr;
        PFNEGLQUERYDMABUFMODIFIERSEXTPROC query_dmabuf_modifiers = nullptr;
        PFNEGLCREATESYNCKHRPROC create_sync = nullptr;
        PFNEGLDESTROYSYNCKHRPROC destroy_sync = nullptr;
        PFNEGLWAITSYNCKHRPROC wait_sync = nullptr;
        PFNEGLDUPNATIVEFENCEFDANDROIDPROC dup_native_fence_fd = nullptr;
        PFNGLEGLIMAGETARGETTEXTURE2DOESPROC gl_egl_image_target_texture_2d = nullptr;
        PFNGLEGLIMAGETARGETRENDERBUFFERSTORAGEOESPROC gl_egl_image_target_renderbuffer_storage = nullptr;
        PFNGLGETGRAPHICSRESETSTATUSKHRPROC gl_get_graphics_reset_status = nullptr;
        PFNGLDEBUGMESSAGECALLBACKKHRPROC gl_debug_message_callback = nullptr;
    };

    struct GlExtensions {
        bool oes_egl_image = false;
        bool oes_egl_image_external_essl3 = false;
        bool ext_texture_format_bgra8888 = false;
        bool ext_read_format_bgra = false;
        bool ext_color_buffer_float = false;
        bool ext_color_buffer_half_float = false;
        bool khr_robustness = false;
        bool khr_debug = false;
    };

    class EglContextGuard {
    public:
        EglContextGuard() noexcept = default;
        explicit EglContextGuard(EGLDisplay display, EGLContext context) noexcept;
        ~EglContextGuard();

        EglContextGuard(const EglContextGuard&) = delete;
        EglContextGuard& operator=(const EglContextGuard&) = delete;
        EglContextGuard(EglContextGuard&& other) noexcept;
        EglContextGuard& operator=(EglContextGuard&& other) noexcept;

        [[nodiscard]] bool is_valid() const noexcept { return m_state.ok; }
        void release() noexcept;

    private:
        struct State {
            EGLDisplay prev_display = EGL_NO_DISPLAY;
            EGLSurface prev_draw = EGL_NO_SURFACE;
            EGLSurface prev_read = EGL_NO_SURFACE;
            EGLContext prev_context = EGL_NO_CONTEXT;
            bool switched = false;
            bool ok = false;
        };

        State m_state{};
    };

    class Egl {
    public:
        Egl() = default;
        ~Egl();

        Egl(const Egl&) = delete;
        Egl& operator=(const Egl&) = delete;

        [[nodiscard]] bool init(int backend_drm_fd);

        [[nodiscard]] EGLDisplay display() const noexcept { return m_display; }
        [[nodiscard]] EGLContext context() const noexcept { return m_context; }
        [[nodiscard]] int drm_fd() const noexcept { return m_drm_fd; }
        [[nodiscard]] bool is_software() const noexcept { return m_software; }
        [[nodiscard]] const EglExtensions& egl_exts() const noexcept { return m_egl_exts; }
        [[nodiscard]] const GlExtensions& gl_exts() const noexcept { return m_gl_exts; }
        [[nodiscard]] const EglProcs& procs() const noexcept { return m_procs; }

        [[nodiscard]] EglContextGuard make_current() const noexcept { return EglContextGuard(m_display, m_context); }

        [[nodiscard]] EGLImageKHR create_dmabuf_image(const wlr_dmabuf_attributes& attribs,
                                                      wlr_color_encoding encoding = WLR_COLOR_ENCODING_NONE,
                                                      wlr_color_range range = WLR_COLOR_RANGE_NONE) const;
        void destroy_image(EGLImageKHR image) const noexcept;

        [[nodiscard]] bool wait_sync_fd(int sync_fd) const noexcept;
        [[nodiscard]] int create_sync_fd() const noexcept;

    private:
        bool init_display(int backend_drm_fd);
        bool init_context();
        void query_gl_extensions();

        EGLDisplay m_display = EGL_NO_DISPLAY;
        EGLContext m_context = EGL_NO_CONTEXT;
        int m_drm_fd = -1;
        bool m_software = false;
        EglExtensions m_egl_exts{};
        GlExtensions m_gl_exts{};
        EglProcs m_procs{};
    };

}
