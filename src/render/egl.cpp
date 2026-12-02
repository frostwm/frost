#include "frost/render/egl.hpp"
#include "frost/log.hpp"

#include <drm_fourcc.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <xf86drm.h>

#include <array>
#include <cstdlib>
#include <string_view>
#include <vector>

namespace frost::render {

    namespace {

        constexpr EGLint egl_platform_device_ext = 0x313F;
        constexpr EGLint egl_platform_surfaceless_mesa = 0x31DD;
        constexpr EGLint egl_drm_device_file_ext = 0x3233;
        constexpr EGLint egl_drm_render_node_file_ext = 0x3377;

        [[nodiscard]] bool has_ext(const char* ext_str, std::string_view needle) noexcept {
            if (!ext_str || needle.empty()) {
                return false;
            }
            std::string_view exts(ext_str);
            while (!exts.empty()) {
                const size_t space = exts.find(' ');
                const std::string_view token = (space == std::string_view::npos) ? exts : exts.substr(0, space);
                if (token == needle) {
                    return true;
                }
                if (space == std::string_view::npos) {
                    break;
                }
                exts.remove_prefix(space + 1);
            }
            return false;
        }

        template <typename Fn>
        void load_proc(Fn& out, const char* name) noexcept {
            out = reinterpret_cast<Fn>(eglGetProcAddress(name));
        }

        [[nodiscard]] int open_render_node_from_fd(int drm_fd) noexcept {
            if (drm_fd < 0) {
                return -1;
            }
            struct stat st{};
            if (fstat(drm_fd, &st) == 0) {
                drmDevice* dev = nullptr;
                if (drmGetDeviceFromDevId(st.st_rdev, 0, &dev) == 0 && dev) {
                    int fd = -1;
                    if ((dev->available_nodes & (1 << DRM_NODE_RENDER)) != 0 && dev->nodes[DRM_NODE_RENDER]) {
                        fd = open(dev->nodes[DRM_NODE_RENDER], O_RDWR | O_CLOEXEC);
                    }
                    drmFreeDevice(&dev);
                    if (fd >= 0) {
                        return fd;
                    }
                }
            }
            return fcntl(drm_fd, F_DUPFD_CLOEXEC, 0);
        }

        [[nodiscard]] bool path_matches_fd(const char* path, int fd) noexcept {
            if (!path || fd < 0) {
                return false;
            }
            struct stat fd_st{};
            struct stat path_st{};
            if (fstat(fd, &fd_st) != 0 || stat(path, &path_st) != 0) {
                return false;
            }
            if (fd_st.st_rdev == path_st.st_rdev) {
                return true;
            }
            drmDevice* fd_dev = nullptr;
            drmDevice* path_dev = nullptr;
            bool equal = false;
            if (drmGetDeviceFromDevId(fd_st.st_rdev, 0, &fd_dev) == 0 &&
                drmGetDeviceFromDevId(path_st.st_rdev, 0, &path_dev) == 0) {
                equal = drmDevicesEqual(fd_dev, path_dev) != 0;
            }
            drmFreeDevice(&fd_dev);
            drmFreeDevice(&path_dev);
            return equal;
        }

        [[nodiscard]] bool device_matches_drm_fd(EGLDeviceEXT device, const EglProcs& procs, int render_fd,
                                                 int backend_fd) noexcept {
            if (!procs.query_device_string || (render_fd < 0 && backend_fd < 0)) {
                return false;
            }
            const char* dev_exts = procs.query_device_string(device, EGL_EXTENSIONS);
            if (has_ext(dev_exts, "EGL_EXT_device_drm_render_node")) {
                const char* node = procs.query_device_string(device, egl_drm_render_node_file_ext);
                if (path_matches_fd(node, render_fd) || path_matches_fd(node, backend_fd)) {
                    return true;
                }
            }
            if (has_ext(dev_exts, "EGL_EXT_device_drm")) {
                const char* node = procs.query_device_string(device, egl_drm_device_file_ext);
                if (path_matches_fd(node, backend_fd) || path_matches_fd(node, render_fd)) {
                    return true;
                }
            }
            return false;
        }

#ifndef NDEBUG
        void GL_APIENTRY gl_debug_callback(GLenum /*source*/, GLenum type, GLuint /*id*/, GLenum severity,
                                           GLsizei /*length*/, const GLchar* message, const void* /*user*/) {
            if (type == GL_DEBUG_TYPE_ERROR_KHR || severity == GL_DEBUG_SEVERITY_HIGH_KHR) {
                log_error("GL: {}", message ? message : "");
            } else {
                log_debug("GL: {}", message ? message : "");
            }
        }
#endif

        [[nodiscard]] EGLint egl_color_space_hint(wlr_color_encoding encoding) noexcept {
            switch (encoding) {
                case WLR_COLOR_ENCODING_BT601:
                    return EGL_ITU_REC601_EXT;
                case WLR_COLOR_ENCODING_BT709:
                    return EGL_ITU_REC709_EXT;
                case WLR_COLOR_ENCODING_BT2020:
                    return EGL_ITU_REC2020_EXT;
                default:
                    return 0;
            }
        }

        [[nodiscard]] EGLint egl_sample_range_hint(wlr_color_range range) noexcept {
            switch (range) {
                case WLR_COLOR_RANGE_FULL:
                    return EGL_YUV_FULL_RANGE_EXT;
                case WLR_COLOR_RANGE_LIMITED:
                    return EGL_YUV_NARROW_RANGE_EXT;
                default:
                    return 0;
            }
        }

        bool push_egl_context(EGLDisplay display, EGLContext context, EglContextState& state) noexcept {
            state.prev_display = eglGetCurrentDisplay();
            state.prev_draw = eglGetCurrentSurface(EGL_DRAW);
            state.prev_read = eglGetCurrentSurface(EGL_READ);
            state.prev_context = eglGetCurrentContext();
            state.switched = false;
            state.ok = false;
            if (state.prev_display == display && state.prev_context == context && state.prev_draw == EGL_NO_SURFACE &&
                state.prev_read == EGL_NO_SURFACE) {
                state.ok = true;
                return true;
            }
            if (eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context) == EGL_TRUE) {
                state.switched = true;
                state.ok = true;
                return true;
            }
            return false;
        }

        void pop_egl_context(EglContextState& state) noexcept {
            if (!state.switched) {
                return;
            }
            state.switched = false;
            if (state.prev_display != EGL_NO_DISPLAY) {
                eglMakeCurrent(state.prev_display, state.prev_draw, state.prev_read, state.prev_context);
            } else {
                EGLDisplay cur = eglGetCurrentDisplay();
                if (cur != EGL_NO_DISPLAY) {
                    eglMakeCurrent(cur, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
                }
            }
        }

    }

    EglContextGuard::EglContextGuard(EGLDisplay display, EGLContext context) noexcept {
        static_cast<void>(push_egl_context(display, context, m_state));
    }

    EglContextGuard::~EglContextGuard() {
        pop_egl_context(m_state);
    }

    bool Egl::push_context(EglContextState& state) const noexcept {
        return push_egl_context(m_display, m_context, state);
    }

    void Egl::pop_context(EglContextState& state) const noexcept {
        pop_egl_context(state);
    }

    Egl::~Egl() {
        if (m_display != EGL_NO_DISPLAY) {
            if (eglGetCurrentContext() == m_context) {
                eglMakeCurrent(m_display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
            }
            if (m_context != EGL_NO_CONTEXT) {
                eglDestroyContext(m_display, m_context);
                m_context = EGL_NO_CONTEXT;
            }
            eglTerminate(m_display);
            m_display = EGL_NO_DISPLAY;
        }
        if (m_drm_fd >= 0) {
            close(m_drm_fd);
            m_drm_fd = -1;
        }
    }

    bool Egl::init(int backend_drm_fd) {
        if (!init_display(backend_drm_fd)) {
            return false;
        }
        if (!init_context()) {
            return false;
        }
        query_gl_extensions();
        return true;
    }

    bool Egl::init_display(int backend_drm_fd) {
        const char* sw_env = std::getenv("WLR_RENDERER_FORCE_SOFTWARE");
        const bool force_sw = sw_env && std::string_view(sw_env) == "1";

        if (!force_sw && backend_drm_fd >= 0) {
            m_drm_fd = open_render_node_from_fd(backend_drm_fd);
        }

        const char* client_exts = eglQueryString(EGL_NO_DISPLAY, EGL_EXTENSIONS);
        load_proc(m_procs.get_platform_display, "eglGetPlatformDisplayEXT");
        load_proc(m_procs.query_devices, "eglQueryDevicesEXT");
        load_proc(m_procs.query_device_string, "eglQueryDeviceStringEXT");

        EGLDeviceEXT chosen_device = EGL_NO_DEVICE_EXT;
        if (has_ext(client_exts, "EGL_EXT_device_enumeration") && has_ext(client_exts, "EGL_EXT_platform_device") &&
            m_procs.query_devices && m_procs.get_platform_display) {
            EGLint num_devices = 0;
            if (m_procs.query_devices(0, nullptr, &num_devices) == EGL_TRUE && num_devices > 0) {
                std::vector<EGLDeviceEXT> devices(static_cast<size_t>(num_devices));
                if (m_procs.query_devices(num_devices, devices.data(), &num_devices) == EGL_TRUE) {
                    devices.resize(static_cast<size_t>(num_devices));

                    if (!force_sw && (m_drm_fd >= 0 || backend_drm_fd >= 0)) {
                        for (EGLDeviceEXT dev : devices) {
                            if (device_matches_drm_fd(dev, m_procs, m_drm_fd, backend_drm_fd)) {
                                chosen_device = dev;
                                break;
                            }
                        }
                    }

                    if (chosen_device == EGL_NO_DEVICE_EXT && !force_sw && m_drm_fd < 0 &&
                        m_procs.query_device_string) {
                        for (EGLDeviceEXT dev : devices) {
                            const char* dev_exts = m_procs.query_device_string(dev, EGL_EXTENSIONS);
                            if (has_ext(dev_exts, "EGL_MESA_device_software")) {
                                continue;
                            }
                            if (has_ext(dev_exts, "EGL_EXT_device_drm_render_node")) {
                                if (const char* node = m_procs.query_device_string(dev, egl_drm_render_node_file_ext)) {
                                    const int fd = open(node, O_RDWR | O_CLOEXEC);
                                    if (fd >= 0) {
                                        m_drm_fd = fd;
                                        chosen_device = dev;
                                        break;
                                    }
                                }
                            }
                        }
                    }

                    if (chosen_device == EGL_NO_DEVICE_EXT && m_procs.query_device_string) {
                        for (EGLDeviceEXT dev : devices) {
                            const char* dev_exts = m_procs.query_device_string(dev, EGL_EXTENSIONS);
                            if (has_ext(dev_exts, "EGL_MESA_device_software")) {
                                chosen_device = dev;
                                m_software = true;
                                break;
                            }
                        }
                    }
                }
            }
        }

        if (chosen_device != EGL_NO_DEVICE_EXT && m_procs.get_platform_display) {
            m_display = m_procs.get_platform_display(egl_platform_device_ext, chosen_device, nullptr);
        }
        if (m_display == EGL_NO_DISPLAY && has_ext(client_exts, "EGL_MESA_platform_surfaceless") &&
            m_procs.get_platform_display) {
            m_display = m_procs.get_platform_display(egl_platform_surfaceless_mesa, EGL_DEFAULT_DISPLAY, nullptr);
            if (force_sw) {
                m_software = true;
            }
        }
        if (m_display == EGL_NO_DISPLAY) {
            m_display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
        }
        if (m_display == EGL_NO_DISPLAY) {
            log_error("failed to obtain EGL display");
            return false;
        }

        EGLint major = 0;
        EGLint minor = 0;
        if (eglInitialize(m_display, &major, &minor) != EGL_TRUE) {
            log_error("eglInitialize failed (0x{:x})", static_cast<unsigned>(eglGetError()));
            m_display = EGL_NO_DISPLAY;
            return false;
        }

        if (eglBindAPI(EGL_OPENGL_ES_API) != EGL_TRUE) {
            log_error("eglBindAPI(EGL_OPENGL_ES_API) failed");
            return false;
        }

        const char* disp_exts = eglQueryString(m_display, EGL_EXTENSIONS);
        m_egl_exts.image_base = has_ext(disp_exts, "EGL_KHR_image_base");
        m_egl_exts.dmabuf_import = has_ext(disp_exts, "EGL_EXT_image_dma_buf_import");
        m_egl_exts.dmabuf_import_modifiers = has_ext(disp_exts, "EGL_EXT_image_dma_buf_import_modifiers");
        m_egl_exts.no_config_context = has_ext(disp_exts, "EGL_KHR_no_config_context");
        m_egl_exts.surfaceless_context = has_ext(disp_exts, "EGL_KHR_surfaceless_context");
        m_egl_exts.context_priority = has_ext(disp_exts, "EGL_IMG_context_priority");
        m_egl_exts.create_context_robustness = has_ext(disp_exts, "EGL_EXT_create_context_robustness");
        m_egl_exts.fence_sync = has_ext(disp_exts, "EGL_KHR_fence_sync");
        m_egl_exts.wait_sync = has_ext(disp_exts, "EGL_KHR_wait_sync");
        m_egl_exts.native_fence_sync = has_ext(disp_exts, "EGL_ANDROID_native_fence_sync");

        if (!m_egl_exts.surfaceless_context) {
            log_error("EGL_KHR_surfaceless_context is required");
            return false;
        }

        if (m_egl_exts.image_base) {
            load_proc(m_procs.create_image, "eglCreateImageKHR");
            load_proc(m_procs.destroy_image, "eglDestroyImageKHR");
        }
        if (m_egl_exts.dmabuf_import_modifiers) {
            load_proc(m_procs.query_dmabuf_formats, "eglQueryDmaBufFormatsEXT");
            load_proc(m_procs.query_dmabuf_modifiers, "eglQueryDmaBufModifiersEXT");
        }
        if (m_egl_exts.fence_sync) {
            load_proc(m_procs.create_sync, "eglCreateSyncKHR");
            load_proc(m_procs.destroy_sync, "eglDestroySyncKHR");
        }
        if (m_egl_exts.wait_sync) {
            load_proc(m_procs.wait_sync, "eglWaitSyncKHR");
        }
        if (m_egl_exts.native_fence_sync) {
            load_proc(m_procs.dup_native_fence_fd, "eglDupNativeFenceFDANDROID");
        }

        const char* vendor = eglQueryString(m_display, EGL_VENDOR);
        log_info("initialized EGL {}.{} ({}, software={})", major, minor, vendor ? vendor : "unknown", m_software);
        return true;
    }

    bool Egl::init_context() {
        EGLConfig config = EGL_NO_CONFIG_KHR;
        if (!m_egl_exts.no_config_context) {
            constexpr std::array<EGLint, 5> cfg_attribs = {
                EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_NONE,
            };
            EGLint num_cfg = 0;
            if (eglChooseConfig(m_display, cfg_attribs.data(), &config, 1, &num_cfg) != EGL_TRUE || num_cfg == 0) {
                log_error("failed to choose fallback EGLConfig");
                return false;
            }
        }

        auto try_create = [&](bool with_priority, bool with_robustness) {
            std::vector<EGLint> attribs = {
                EGL_CONTEXT_MAJOR_VERSION,
                3,
                EGL_CONTEXT_MINOR_VERSION,
                0,
            };
            if (with_priority && m_egl_exts.context_priority) {
                attribs.push_back(EGL_CONTEXT_PRIORITY_LEVEL_IMG);
                attribs.push_back(EGL_CONTEXT_PRIORITY_HIGH_IMG);
            }
            if (with_robustness && m_egl_exts.create_context_robustness) {
                attribs.push_back(EGL_CONTEXT_OPENGL_RESET_NOTIFICATION_STRATEGY_EXT);
                attribs.push_back(EGL_LOSE_CONTEXT_ON_RESET_EXT);
            }
            attribs.push_back(EGL_NONE);
            return eglCreateContext(m_display, config, EGL_NO_CONTEXT, attribs.data());
        };

        m_context = try_create(true, true);
        if (m_context == EGL_NO_CONTEXT) {
            m_context = try_create(false, true);
        }
        if (m_context == EGL_NO_CONTEXT) {
            m_context = try_create(false, false);
        }
        if (m_context == EGL_NO_CONTEXT) {
            log_error("failed to create GLES 3.0 EGLContext (0x{:x})", static_cast<unsigned>(eglGetError()));
            return false;
        }
        return true;
    }

    void Egl::query_gl_extensions() {
        const auto guard = make_current();
        if (!guard.is_valid()) {
            log_error("failed to make EGL context current during init");
            return;
        }

        const auto* gl_ver = reinterpret_cast<const char*>(glGetString(GL_VERSION));
        const auto* gl_ren = reinterpret_cast<const char*>(glGetString(GL_RENDERER));
        log_info("using {} on {}", gl_ver ? gl_ver : "OpenGL ES", gl_ren ? gl_ren : "unknown GPU");

        if (gl_ren) {
            const std::string_view ren(gl_ren);
            if (ren.contains("llvmpipe") || ren.contains("softpipe") || ren.contains("swrast")) {
                m_software = true;
            }
        }

        GLint num_exts = 0;
        glGetIntegerv(GL_NUM_EXTENSIONS, &num_exts);
        for (GLint i = 0; i < num_exts; ++i) {
            const auto* ext = reinterpret_cast<const char*>(glGetStringi(GL_EXTENSIONS, static_cast<GLuint>(i)));
            if (!ext) {
                continue;
            }
            const std::string_view name(ext);
            if (name == "GL_OES_EGL_image") {
                m_gl_exts.oes_egl_image = true;
            } else if (name == "GL_OES_EGL_image_external_essl3") {
                m_gl_exts.oes_egl_image_external_essl3 = true;
            } else if (name == "GL_EXT_texture_format_BGRA8888") {
                m_gl_exts.ext_texture_format_bgra8888 = true;
            } else if (name == "GL_EXT_read_format_bgra") {
                m_gl_exts.ext_read_format_bgra = true;
            } else if (name == "GL_EXT_color_buffer_float") {
                m_gl_exts.ext_color_buffer_float = true;
            } else if (name == "GL_EXT_color_buffer_half_float") {
                m_gl_exts.ext_color_buffer_half_float = true;
            } else if (name == "GL_KHR_robustness" || name == "GL_EXT_robustness") {
                m_gl_exts.khr_robustness = true;
            } else if (name == "GL_KHR_debug") {
                m_gl_exts.khr_debug = true;
            }
        }

        if (m_gl_exts.oes_egl_image) {
            load_proc(m_procs.gl_egl_image_target_texture_2d, "glEGLImageTargetTexture2DOES");
            load_proc(m_procs.gl_egl_image_target_renderbuffer_storage, "glEGLImageTargetRenderbufferStorageOES");
        }
        if (m_gl_exts.khr_robustness) {
            load_proc(m_procs.gl_get_graphics_reset_status, "glGetGraphicsResetStatusKHR");
            if (!m_procs.gl_get_graphics_reset_status) {
                load_proc(m_procs.gl_get_graphics_reset_status, "glGetGraphicsResetStatusEXT");
            }
        }
#ifndef NDEBUG
        if (m_gl_exts.khr_debug) {
            load_proc(m_procs.gl_debug_message_callback, "glDebugMessageCallbackKHR");
            if (m_procs.gl_debug_message_callback) {
                glEnable(GL_DEBUG_OUTPUT_KHR);
                glEnable(GL_DEBUG_OUTPUT_SYNCHRONOUS_KHR);
                m_procs.gl_debug_message_callback(gl_debug_callback, nullptr);
            }
        }
#endif
    }

    EGLImageKHR Egl::create_dmabuf_image(const wlr_dmabuf_attributes& attribs, wlr_color_encoding encoding,
                                         wlr_color_range range) const {
        if (!m_egl_exts.image_base || !m_egl_exts.dmabuf_import || !m_procs.create_image) {
            return EGL_NO_IMAGE_KHR;
        }
        if (attribs.n_planes <= 0 || attribs.n_planes > WLR_DMABUF_MAX_PLANES) {
            return EGL_NO_IMAGE_KHR;
        }

        const bool has_modifier = attribs.modifier != DRM_FORMAT_MOD_INVALID;
        if (has_modifier && !m_egl_exts.dmabuf_import_modifiers && attribs.modifier != DRM_FORMAT_MOD_LINEAR) {
            return EGL_NO_IMAGE_KHR;
        }

        constexpr std::array<EGLint, 4> plane_fd_keys = {
            EGL_DMA_BUF_PLANE0_FD_EXT,
            EGL_DMA_BUF_PLANE1_FD_EXT,
            EGL_DMA_BUF_PLANE2_FD_EXT,
            EGL_DMA_BUF_PLANE3_FD_EXT,
        };
        constexpr std::array<EGLint, 4> plane_offset_keys = {
            EGL_DMA_BUF_PLANE0_OFFSET_EXT,
            EGL_DMA_BUF_PLANE1_OFFSET_EXT,
            EGL_DMA_BUF_PLANE2_OFFSET_EXT,
            EGL_DMA_BUF_PLANE3_OFFSET_EXT,
        };
        constexpr std::array<EGLint, 4> plane_pitch_keys = {
            EGL_DMA_BUF_PLANE0_PITCH_EXT,
            EGL_DMA_BUF_PLANE1_PITCH_EXT,
            EGL_DMA_BUF_PLANE2_PITCH_EXT,
            EGL_DMA_BUF_PLANE3_PITCH_EXT,
        };
        constexpr std::array<EGLint, 4> plane_mod_lo_keys = {
            EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT,
            EGL_DMA_BUF_PLANE1_MODIFIER_LO_EXT,
            EGL_DMA_BUF_PLANE2_MODIFIER_LO_EXT,
            EGL_DMA_BUF_PLANE3_MODIFIER_LO_EXT,
        };
        constexpr std::array<EGLint, 4> plane_mod_hi_keys = {
            EGL_DMA_BUF_PLANE0_MODIFIER_HI_EXT,
            EGL_DMA_BUF_PLANE1_MODIFIER_HI_EXT,
            EGL_DMA_BUF_PLANE2_MODIFIER_HI_EXT,
            EGL_DMA_BUF_PLANE3_MODIFIER_HI_EXT,
        };

        std::array<EGLint, 64> attrs{};
        size_t i = 0;
        auto push = [&](EGLint k, EGLint v) {
            attrs[i++] = k;
            attrs[i++] = v;
        };

        push(EGL_WIDTH, attribs.width);
        push(EGL_HEIGHT, attribs.height);
        push(EGL_LINUX_DRM_FOURCC_EXT, static_cast<EGLint>(attribs.format));
        push(EGL_IMAGE_PRESERVED_KHR, EGL_TRUE);

        for (int p = 0; p < attribs.n_planes; ++p) {
            push(plane_fd_keys[static_cast<size_t>(p)], attribs.fd[p]);
            push(plane_offset_keys[static_cast<size_t>(p)], static_cast<EGLint>(attribs.offset[p]));
            push(plane_pitch_keys[static_cast<size_t>(p)], static_cast<EGLint>(attribs.stride[p]));
            if (has_modifier && m_egl_exts.dmabuf_import_modifiers) {
                push(plane_mod_lo_keys[static_cast<size_t>(p)], static_cast<EGLint>(attribs.modifier & 0xFFFFFFFFU));
                push(plane_mod_hi_keys[static_cast<size_t>(p)], static_cast<EGLint>(attribs.modifier >> 32U));
            }
        }

        if (const EGLint cs = egl_color_space_hint(encoding); cs != 0) {
            push(EGL_YUV_COLOR_SPACE_HINT_EXT, cs);
        }
        if (const EGLint sr = egl_sample_range_hint(range); sr != 0) {
            push(EGL_SAMPLE_RANGE_HINT_EXT, sr);
        }

        attrs[i] = EGL_NONE;

        return m_procs.create_image(m_display, EGL_NO_CONTEXT, EGL_LINUX_DMA_BUF_EXT, nullptr, attrs.data());
    }

    void Egl::destroy_image(EGLImageKHR image) const noexcept {
        if (image != EGL_NO_IMAGE_KHR && m_procs.destroy_image) {
            m_procs.destroy_image(m_display, image);
        }
    }

    bool Egl::wait_sync_fd(int sync_fd) const noexcept {
        if (sync_fd < 0) {
            return false;
        }
        if (!m_egl_exts.native_fence_sync || !m_egl_exts.wait_sync || !m_procs.create_sync || !m_procs.destroy_sync ||
            !m_procs.wait_sync) {
            close(sync_fd);
            return false;
        }

        const std::array<EGLint, 3> attrs = {
            EGL_SYNC_NATIVE_FENCE_FD_ANDROID,
            sync_fd,
            EGL_NONE,
        };
        EGLSyncKHR sync = m_procs.create_sync(m_display, EGL_SYNC_NATIVE_FENCE_ANDROID, attrs.data());
        if (sync == EGL_NO_SYNC_KHR) {
            close(sync_fd);
            return false;
        }

        const bool ok = m_procs.wait_sync(m_display, sync, 0) == EGL_TRUE;
        m_procs.destroy_sync(m_display, sync);
        return ok;
    }

    int Egl::create_sync_fd() const noexcept {
        if (!m_egl_exts.native_fence_sync || !m_procs.create_sync || !m_procs.destroy_sync ||
            !m_procs.dup_native_fence_fd) {
            return -1;
        }

        const std::array<EGLint, 1> attrs = {EGL_NONE};
        EGLSyncKHR sync = m_procs.create_sync(m_display, EGL_SYNC_NATIVE_FENCE_ANDROID, attrs.data());
        if (sync == EGL_NO_SYNC_KHR) {
            return -1;
        }
        glFlush();
        const int fd = m_procs.dup_native_fence_fd(m_display, sync);
        m_procs.destroy_sync(m_display, sync);
        return fd;
    }

}
