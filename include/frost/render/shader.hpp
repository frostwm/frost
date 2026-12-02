#pragma once

#include "frost/render/egl.hpp"

#include <string_view>

namespace frost::render {

    struct RectProgram {
        GLuint program = 0;
        GLint u_proj = -1;
        GLint u_color = -1;
    };

    struct TexProgram {
        GLuint program = 0;
        GLint u_proj = -1;
        GLint u_tex_proj = -1;
        GLint u_tex = -1;
        GLint u_alpha = -1;
        GLint u_has_alpha = -1;
        GLint u_tf = -1;
        GLint u_has_color_matrix = -1;
        GLint u_color_matrix = -1;
        GLint u_luminance_mult = -1;
        GLint u_encode_output = -1;
    };

    struct OutputEncodeProgram {
        GLuint program = 0;
        GLint u_proj = -1;
        GLint u_tex_proj = -1;
        GLint u_tex = -1;
        GLint u_lut = -1;
        GLint u_lut_scale = -1;
        GLint u_lut_offset = -1;
    };

    class ShaderCache {
    public:
        ShaderCache() = default;
        ~ShaderCache();

        ShaderCache(const ShaderCache&) = delete;
        ShaderCache& operator=(const ShaderCache&) = delete;

        [[nodiscard]] bool init(const GlExtensions& gl_exts);
        void destroy() noexcept;

        [[nodiscard]] const RectProgram& rect() const noexcept { return m_rect; }
        [[nodiscard]] const TexProgram& tex_2d() const noexcept { return m_tex_2d; }
        [[nodiscard]] const TexProgram& tex_oes() const noexcept { return m_tex_oes; }
        [[nodiscard]] const OutputEncodeProgram& output_encode() const noexcept { return m_output_encode; }
        [[nodiscard]] bool has_tex_oes() const noexcept { return m_tex_oes.program != 0; }

    private:
        [[nodiscard]] static GLuint compile(GLenum type, std::string_view prefix, std::string_view src);
        [[nodiscard]] static GLuint link(GLuint vert, GLuint frag);

        RectProgram m_rect{};
        TexProgram m_tex_2d{};
        TexProgram m_tex_oes{};
        OutputEncodeProgram m_output_encode{};
    };

}
