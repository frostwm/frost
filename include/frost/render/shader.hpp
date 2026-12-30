#pragma once

#include "frost/render/egl.hpp"

#include <string_view>

namespace frost::render {

    struct RectProgram {
        GLuint program = 0;
        GLint u_proj = -1;
        GLint u_color = -1;
        GLint u_round_center = -1;
        GLint u_round_half = -1;
        GLint u_round_radius = -1;
        GLint u_round_power = -1;
    };

    struct BorderProgram {
        GLuint program = 0;
        GLint u_proj = -1;
        GLint u_color = -1;
        GLint u_outer_center = -1;
        GLint u_outer_half = -1;
        GLint u_outer_radius = -1;
        GLint u_inner_center = -1;
        GLint u_inner_half = -1;
        GLint u_inner_radius = -1;
        GLint u_round_power = -1;
    };

    struct ShadowProgram {
        GLuint program = 0;
        GLint u_proj = -1;
        GLint u_color = -1;
        GLint u_caster_center = -1;
        GLint u_caster_half = -1;
        GLint u_caster_radius = -1;
        GLint u_cutout_center = -1;
        GLint u_cutout_half = -1;
        GLint u_cutout_radius = -1;
        GLint u_round_power = -1;
        GLint u_softness = -1;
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
        GLint u_round_center = -1;
        GLint u_round_half = -1;
        GLint u_round_radius = -1;
        GLint u_round_power = -1;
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
        [[nodiscard]] const BorderProgram& border() const noexcept { return m_border; }
        [[nodiscard]] const ShadowProgram& shadow() const noexcept { return m_shadow; }
        [[nodiscard]] const TexProgram& tex_2d() const noexcept { return m_tex_2d; }
        [[nodiscard]] const TexProgram& tex_oes() const noexcept { return m_tex_oes; }
        [[nodiscard]] const OutputEncodeProgram& output_encode() const noexcept { return m_output_encode; }
        [[nodiscard]] bool has_tex_oes() const noexcept { return m_tex_oes.program != 0; }

    private:
        [[nodiscard]] static GLuint compile(GLenum type, std::string_view prefix, std::string_view src,
                                            std::string_view suffix = "");
        [[nodiscard]] static GLuint link(GLuint vert, GLuint frag);

        RectProgram m_rect{};
        BorderProgram m_border{};
        ShadowProgram m_shadow{};
        TexProgram m_tex_2d{};
        TexProgram m_tex_oes{};
        OutputEncodeProgram m_output_encode{};
    };

}
