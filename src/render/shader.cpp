#include "frost/render/shader.hpp"
#include "frost/log.hpp"

#include <array>
#include <string>

namespace frost::render {

    namespace {

        constexpr char k_rect_vert_data[] = {
#embed "../../resources/shaders/rect.vert"
        };
        constexpr std::string_view k_rect_vert(k_rect_vert_data, sizeof(k_rect_vert_data));

        constexpr char k_rect_frag_data[] = {
#embed "../../resources/shaders/rect.frag"
        };
        constexpr std::string_view k_rect_frag(k_rect_frag_data, sizeof(k_rect_frag_data));

        constexpr char k_border_frag_data[] = {
#embed "../../resources/shaders/border.frag"
        };
        constexpr std::string_view k_border_frag(k_border_frag_data, sizeof(k_border_frag_data));

        constexpr char k_shadow_frag_data[] = {
#embed "../../resources/shaders/shadow.frag"
        };
        constexpr std::string_view k_shadow_frag(k_shadow_frag_data, sizeof(k_shadow_frag_data));

        constexpr char k_tex_vert_data[] = {
#embed "../../resources/shaders/tex.vert"
        };
        constexpr std::string_view k_tex_vert(k_tex_vert_data, sizeof(k_tex_vert_data));

        constexpr char k_tex_frag_data[] = {
#embed "../../resources/shaders/tex.frag"
        };
        constexpr std::string_view k_tex_frag(k_tex_frag_data, sizeof(k_tex_frag_data));

        constexpr char k_output_encode_frag_data[] = {
#embed "../../resources/shaders/output_encode.frag"
        };
        constexpr std::string_view k_output_encode_frag(k_output_encode_frag_data, sizeof(k_output_encode_frag_data));

        constexpr char k_rounded_box_data[] = {
#embed "../../resources/shaders/rounded_box.glsl"
        };
        constexpr std::string_view k_rounded_box(k_rounded_box_data, sizeof(k_rounded_box_data));

    }

    ShaderCache::~ShaderCache() {
        destroy();
    }

    GLuint ShaderCache::compile(GLenum type, std::string_view prefix, std::string_view src, std::string_view suffix) {
        const GLuint shader = glCreateShader(type);
        if (shader == 0) {
            return 0;
        }

        std::string combined;
        combined.reserve(src.size() + prefix.size() + suffix.size() + 2);
        if (prefix.empty()) {
            combined.assign(src);
        } else {
            const size_t first_nl = src.find('\n');
            if (first_nl != std::string_view::npos && src.starts_with("#version")) {
                combined.append(src.substr(0, first_nl + 1));
                combined.append(prefix);
                combined.push_back('\n');
                combined.append(src.substr(first_nl + 1));
            } else {
                combined.append(prefix);
                combined.push_back('\n');
                combined.append(src);
            }
        }
        if (!suffix.empty()) {
            combined.push_back('\n');
            combined.append(suffix);
        }

        const GLchar* ptr = combined.c_str();
        const auto len = static_cast<GLint>(combined.size());
        glShaderSource(shader, 1, &ptr, &len);
        glCompileShader(shader);

        GLint status = GL_FALSE;
        glGetShaderiv(shader, GL_COMPILE_STATUS, &status);
        if (status != GL_TRUE) {
            std::array<GLchar, 1024> log_buf{};
            GLsizei log_len = 0;
            glGetShaderInfoLog(shader, static_cast<GLsizei>(log_buf.size()), &log_len, log_buf.data());
            log_error("shader compilation failed: {}", std::string_view(log_buf.data(), static_cast<size_t>(log_len)));
            glDeleteShader(shader);
            return 0;
        }
        return shader;
    }

    GLuint ShaderCache::link(GLuint vert, GLuint frag) {
        const GLuint program = glCreateProgram();
        if (program == 0) {
            return 0;
        }
        glAttachShader(program, vert);
        glAttachShader(program, frag);
        glLinkProgram(program);
        glDetachShader(program, vert);
        glDetachShader(program, frag);

        GLint status = GL_FALSE;
        glGetProgramiv(program, GL_LINK_STATUS, &status);
        if (status != GL_TRUE) {
            std::array<GLchar, 1024> log_buf{};
            GLsizei log_len = 0;
            glGetProgramInfoLog(program, static_cast<GLsizei>(log_buf.size()), &log_len, log_buf.data());
            log_error("shader link failed: {}", std::string_view(log_buf.data(), static_cast<size_t>(log_len)));
            glDeleteProgram(program);
            return 0;
        }
        return program;
    }

    bool ShaderCache::init(const GlExtensions& gl_exts) {
        auto compile_program = [](std::string_view vert_src, std::string_view frag_src,
                                  std::string_view frag_prefix = "", std::string_view frag_suffix = "") -> GLuint {
            const GLuint v = compile(GL_VERTEX_SHADER, "", vert_src);
            const GLuint f = compile(GL_FRAGMENT_SHADER, frag_prefix, frag_src, frag_suffix);
            if (v == 0 || f == 0) {
                glDeleteShader(v);
                glDeleteShader(f);
                return 0;
            }
            const GLuint prog = link(v, f);
            glDeleteShader(v);
            glDeleteShader(f);
            return prog;
        };

        auto build_tex = [&](TexProgram& dst, std::string_view frag_prefix) -> bool {
            dst.program = compile_program(k_tex_vert, k_tex_frag, frag_prefix, k_rounded_box);
            if (dst.program == 0) {
                return false;
            }
            dst.u_proj = glGetUniformLocation(dst.program, "u_proj");
            dst.u_tex_proj = glGetUniformLocation(dst.program, "u_tex_proj");
            dst.u_tex = glGetUniformLocation(dst.program, "u_tex");
            dst.u_alpha = glGetUniformLocation(dst.program, "u_alpha");
            dst.u_has_alpha = glGetUniformLocation(dst.program, "u_has_alpha");
            dst.u_tf = glGetUniformLocation(dst.program, "u_tf");
            dst.u_has_color_matrix = glGetUniformLocation(dst.program, "u_has_color_matrix");
            dst.u_color_matrix = glGetUniformLocation(dst.program, "u_color_matrix");
            dst.u_luminance_mult = glGetUniformLocation(dst.program, "u_luminance_mult");
            dst.u_encode_output = glGetUniformLocation(dst.program, "u_encode_output");
            dst.u_round_center = glGetUniformLocation(dst.program, "u_round_center");
            dst.u_round_half = glGetUniformLocation(dst.program, "u_round_half");
            dst.u_round_radius = glGetUniformLocation(dst.program, "u_round_radius");
            dst.u_round_power = glGetUniformLocation(dst.program, "u_round_power");
            return true;
        };

        m_rect.program = compile_program(k_rect_vert, k_rect_frag, "", k_rounded_box);
        if (m_rect.program == 0) {
            return false;
        }
        m_rect.u_proj = glGetUniformLocation(m_rect.program, "u_proj");
        m_rect.u_color = glGetUniformLocation(m_rect.program, "u_color");
        m_rect.u_round_center = glGetUniformLocation(m_rect.program, "u_round_center");
        m_rect.u_round_half = glGetUniformLocation(m_rect.program, "u_round_half");
        m_rect.u_round_radius = glGetUniformLocation(m_rect.program, "u_round_radius");
        m_rect.u_round_power = glGetUniformLocation(m_rect.program, "u_round_power");

        m_border.program = compile_program(k_rect_vert, k_border_frag, "", k_rounded_box);
        if (m_border.program == 0) {
            return false;
        }
        m_border.u_proj = glGetUniformLocation(m_border.program, "u_proj");
        m_border.u_color = glGetUniformLocation(m_border.program, "u_color");
        m_border.u_outer_center = glGetUniformLocation(m_border.program, "u_outer_center");
        m_border.u_outer_half = glGetUniformLocation(m_border.program, "u_outer_half");
        m_border.u_outer_radius = glGetUniformLocation(m_border.program, "u_outer_radius");
        m_border.u_inner_center = glGetUniformLocation(m_border.program, "u_inner_center");
        m_border.u_inner_half = glGetUniformLocation(m_border.program, "u_inner_half");
        m_border.u_inner_radius = glGetUniformLocation(m_border.program, "u_inner_radius");
        m_border.u_round_power = glGetUniformLocation(m_border.program, "u_round_power");

        m_shadow.program = compile_program(k_rect_vert, k_shadow_frag, "", k_rounded_box);
        if (m_shadow.program == 0) {
            return false;
        }
        m_shadow.u_proj = glGetUniformLocation(m_shadow.program, "u_proj");
        m_shadow.u_color = glGetUniformLocation(m_shadow.program, "u_color");
        m_shadow.u_caster_center = glGetUniformLocation(m_shadow.program, "u_caster_center");
        m_shadow.u_caster_half = glGetUniformLocation(m_shadow.program, "u_caster_half");
        m_shadow.u_caster_radius = glGetUniformLocation(m_shadow.program, "u_caster_radius");
        m_shadow.u_cutout_center = glGetUniformLocation(m_shadow.program, "u_cutout_center");
        m_shadow.u_cutout_half = glGetUniformLocation(m_shadow.program, "u_cutout_half");
        m_shadow.u_cutout_radius = glGetUniformLocation(m_shadow.program, "u_cutout_radius");
        m_shadow.u_round_power = glGetUniformLocation(m_shadow.program, "u_round_power");
        m_shadow.u_softness = glGetUniformLocation(m_shadow.program, "u_softness");

        if (!build_tex(m_tex_2d, "")) {
            return false;
        }

        if (gl_exts.oes_egl_image_external_essl3) {
            if (!build_tex(m_tex_oes, "#define EXTERNAL_OES")) {
                log_error("failed to compile external OES texture shader");
            }
        }

        m_output_encode.program = compile_program(k_tex_vert, k_output_encode_frag);
        if (m_output_encode.program != 0) {
            m_output_encode.u_proj = glGetUniformLocation(m_output_encode.program, "u_proj");
            m_output_encode.u_tex_proj = glGetUniformLocation(m_output_encode.program, "u_tex_proj");
            m_output_encode.u_tex = glGetUniformLocation(m_output_encode.program, "u_tex");
            m_output_encode.u_lut = glGetUniformLocation(m_output_encode.program, "u_lut");
            m_output_encode.u_lut_scale = glGetUniformLocation(m_output_encode.program, "u_lut_scale");
            m_output_encode.u_lut_offset = glGetUniformLocation(m_output_encode.program, "u_lut_offset");
        }

        return true;
    }

    void ShaderCache::destroy() noexcept {
        const bool has_ctx = eglGetCurrentContext() != EGL_NO_CONTEXT;
        auto release = [has_ctx](auto& prog) noexcept {
            if (prog.program != 0) {
                if (has_ctx) {
                    glDeleteProgram(prog.program);
                }
                prog = {};
            }
        };
        release(m_rect);
        release(m_border);
        release(m_shadow);
        release(m_tex_2d);
        release(m_tex_oes);
        release(m_output_encode);
    }

}
