#pragma once

#include "frost/render/egl.hpp"
#include "frost/util.hpp"
#include "frost/wlroots.hpp"

#include <array>
#include <cstdint>

namespace frost::render {

    class Renderer;
    struct RenderTarget;

    struct RoundClip {
        wlr_box box{};
        float radius = 0.0f;
        float power = 2.0f;
        float expand = 0.0f;
    };

    struct BorderOptions {
        wlr_box outer_box{};
        wlr_box inner_box{};
        wlr_render_color color{};
        const pixman_region32_t* clip = nullptr;
        float outer_radius = 0.0f;
        float inner_radius = 0.0f;
        float power = 2.0f;
    };

    struct ShadowOptions {
        wlr_box outer_box{};
        wlr_box caster_box{};
        wlr_box cutout_box{};
        wlr_render_color color{};
        const pixman_region32_t* clip = nullptr;
        float caster_radius = 0.0f;
        float cutout_radius = 0.0f;
        float power = 2.0f;
        float softness = 0.0f;
    };

    struct TexQuadParams {
        const std::array<float, 9>* proj = nullptr;
        const std::array<float, 9>* tex_proj = nullptr;
        GLenum target = GL_TEXTURE_2D;
        GLuint texture = 0;
        GLint filter = GL_LINEAR;
        float alpha = 1.0f;
        bool has_alpha = false;
        int tf_code = 0;
        const std::array<float, 9>* color_matrix = nullptr;
        float luminance_mult = 1.0f;
        bool encode_output = false;
        const RoundClip* round_clip = nullptr;
        const pixman_region32_t* clip = nullptr;
        int fb_width = 0;
        int fb_height = 0;
    };

    [[nodiscard]] bool draw_textured_quad(Renderer& renderer, const TexQuadParams& params) noexcept;

    struct Pass {
        wlr_render_pass base{};
        Renderer* renderer = nullptr;
        wlr_buffer* buffer = nullptr;
        RenderTarget* target = nullptr;
        wlr_color_transform* color_transform = nullptr;
        wlr_drm_syncobj_timeline* signal_timeline = nullptr;
        uint64_t signal_point = 0;
        int width = 0;
        int height = 0;
        PixmanRegion dirty;
        EglContextGuard ctx_guard;
        bool use_linear = false;
        bool failed = false;

        Pass() = default;
        ~Pass();

        Pass(const Pass&) = delete;
        Pass& operator=(const Pass&) = delete;

        static Pass* from_wlr(wlr_render_pass* wlr_pass) noexcept;
        static Pass* begin(Renderer& renderer, wlr_buffer* buffer, const wlr_buffer_pass_options* options);

        void add_rect(const wlr_render_rect_options& options, const RoundClip* round_clip = nullptr);
        void add_border(const BorderOptions& options);
        void add_shadow(const ShadowOptions& options);
        void add_texture(const wlr_render_texture_options& options, const RoundClip* round_clip = nullptr);
        bool submit();
    };

}
