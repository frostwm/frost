#include "frost/render/pass.hpp"
#include "frost/log.hpp"
#include "frost/render/formats.hpp"
#include "frost/render/renderer.hpp"
#include "frost/render/texture.hpp"
#include "frost/util.hpp"

#include <unistd.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <type_traits>
#include <utility>

namespace frost::render {

    static_assert(std::is_standard_layout_v<Pass>);

    namespace {

        using Mat3 = std::array<float, 9>;

        [[nodiscard]] constexpr Mat3 mat3_mul(const Mat3& a, const Mat3& b) noexcept {
            Mat3 r{};
            for (size_t col = 0; col < 3; ++col) {
                for (size_t row = 0; row < 3; ++row) {
                    r[(col * 3) + row] =
                        (a[row] * b[col * 3]) + (a[3 + row] * b[(col * 3) + 1]) + (a[6 + row] * b[(col * 3) + 2]);
                }
            }
            return r;
        }

        [[nodiscard]] constexpr Mat3 mat3_translate(float x, float y) noexcept {
            return {1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, x, y, 1.0f};
        }

        [[nodiscard]] constexpr Mat3 mat3_scale(float sx, float sy) noexcept {
            return {sx, 0.0f, 0.0f, 0.0f, sy, 0.0f, 0.0f, 0.0f, 1.0f};
        }

        [[nodiscard]] constexpr Mat3 mat3_transform(wl_output_transform transform) noexcept {
            switch (transform) {
                case WL_OUTPUT_TRANSFORM_NORMAL:
                    return {1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f};
                case WL_OUTPUT_TRANSFORM_90:
                    return {0.0f, 1.0f, 0.0f, -1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f};
                case WL_OUTPUT_TRANSFORM_180:
                    return {-1.0f, 0.0f, 0.0f, 0.0f, -1.0f, 0.0f, 0.0f, 0.0f, 1.0f};
                case WL_OUTPUT_TRANSFORM_270:
                    return {0.0f, -1.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f};
                case WL_OUTPUT_TRANSFORM_FLIPPED:
                    return {-1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f};
                case WL_OUTPUT_TRANSFORM_FLIPPED_90:
                    return {0.0f, 1.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f};
                case WL_OUTPUT_TRANSFORM_FLIPPED_180:
                    return {1.0f, 0.0f, 0.0f, 0.0f, -1.0f, 0.0f, 0.0f, 0.0f, 1.0f};
                case WL_OUTPUT_TRANSFORM_FLIPPED_270:
                    return {0.0f, -1.0f, 0.0f, -1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f};
            }
            return {1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f};
        }

        [[nodiscard]] constexpr Mat3 build_dst_proj(const wlr_box& dst, int fb_w, int fb_h) noexcept {
            const float inv_w = 2.0f / static_cast<float>(fb_w);
            const float inv_h = 2.0f / static_cast<float>(fb_h);
            return {
                static_cast<float>(dst.width) * inv_w,
                0.0f,
                0.0f,
                0.0f,
                static_cast<float>(dst.height) * inv_h,
                0.0f,
                (static_cast<float>(dst.x) * inv_w) - 1.0f,
                (static_cast<float>(dst.y) * inv_h) - 1.0f,
                1.0f,
            };
        }

        [[nodiscard]] constexpr Mat3 build_tex_proj(const wlr_fbox& src, uint32_t tex_w, uint32_t tex_h,
                                                    wl_output_transform transform) noexcept {
            const float inv_w = 1.0f / static_cast<float>(tex_w);
            const float inv_h = 1.0f / static_cast<float>(tex_h);
            const Mat3 m_src =
                mat3_mul(mat3_translate(static_cast<float>(src.x) * inv_w, static_cast<float>(src.y) * inv_h),
                         mat3_scale(static_cast<float>(src.width) * inv_w, static_cast<float>(src.height) * inv_h));
            if (transform == WL_OUTPUT_TRANSFORM_NORMAL) {
                return m_src;
            }
            const Mat3 m_rot =
                mat3_mul(mat3_translate(0.5f, 0.5f), mat3_mul(mat3_transform(transform), mat3_translate(-0.5f, -0.5f)));
            return mat3_mul(m_src, m_rot);
        }

        void draw_clipped(Renderer& renderer, const pixman_region32_t* clip, int fb_w, int fb_h) noexcept {
            if (!clip) {
                renderer.set_scissor(false);
                glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
                return;
            }
            int nrects = 0;
            const pixman_box32_t* rects = pixman_region32_rectangles(const_cast<pixman_region32_t*>(clip), &nrects);
            if (nrects <= 0) {
                return;
            }
            renderer.set_scissor(true);
            for (int i = 0; i < nrects; ++i) {
                const int x1 = std::clamp(rects[i].x1, 0, fb_w);
                const int y1 = std::clamp(rects[i].y1, 0, fb_h);
                const int x2 = std::clamp(rects[i].x2, x1, fb_w);
                const int y2 = std::clamp(rects[i].y2, y1, fb_h);
                if (x2 > x1 && y2 > y1) {
                    glScissor(x1, y1, x2 - x1, y2 - y1);
                    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
                }
            }
        }

        [[nodiscard]] int shader_tf_code(wlr_color_transfer_function tf) noexcept {
            switch (tf) {
                case WLR_COLOR_TRANSFER_FUNCTION_SRGB:
                    return 1;
                case WLR_COLOR_TRANSFER_FUNCTION_GAMMA22:
                    return 2;
                case WLR_COLOR_TRANSFER_FUNCTION_ST2084_PQ:
                    return 3;
                case WLR_COLOR_TRANSFER_FUNCTION_BT1886:
                    return 4;
                case WLR_COLOR_TRANSFER_FUNCTION_EXT_LINEAR:
                    return 5;
            }
            return 2;
        }

        [[nodiscard]] bool prepare_draw_region(bool use_linear, const wlr_box& box, const pixman_region32_t* clip,
                                               int fb_w, int fb_h, PixmanRegion& draw_region) noexcept {
            const int x1 = std::clamp(box.x, 0, fb_w);
            const int y1 = std::clamp(box.y, 0, fb_h);
            const int64_t right = static_cast<int64_t>(box.x) + box.width;
            const int64_t bottom = static_cast<int64_t>(box.y) + box.height;
            const int x2 = static_cast<int>(std::clamp(right, static_cast<int64_t>(x1), static_cast<int64_t>(fb_w)));
            const int y2 = static_cast<int>(std::clamp(bottom, static_cast<int64_t>(y1), static_cast<int64_t>(fb_h)));
            if (x2 <= x1 || y2 <= y1) {
                return false;
            }
            if (!use_linear) {
                if (!clip) {
                    return true;
                }
                pixman_box32_t bounds{.x1 = x1, .y1 = y1, .x2 = x2, .y2 = y2};
                return pixman_region32_contains_rectangle(const_cast<pixman_region32_t*>(clip), &bounds) !=
                       PIXMAN_REGION_OUT;
            }
            draw_region = PixmanRegion(x1, y1, x2 - x1, y2 - y1);
            if (clip) {
                pixman_region32_intersect(draw_region.get(), draw_region.get(), const_cast<pixman_region32_t*>(clip));
            }
            return draw_region.not_empty();
        }

        void clear_uncovered_linear(Renderer& renderer, const PixmanRegion& dirty,
                                    const PixmanRegion& draw_region) noexcept {
            PixmanRegion uncovered;
            pixman_region32_subtract(uncovered.get(), const_cast<pixman_region32_t*>(draw_region.get()),
                                     const_cast<pixman_region32_t*>(dirty.get()));
            int nrects = 0;
            const pixman_box32_t* rects = pixman_region32_rectangles(uncovered.get(), &nrects);
            if (nrects <= 0) {
                return;
            }
            renderer.set_scissor(true);
            glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
            for (int i = 0; i < nrects; ++i) {
                const int w = rects[i].x2 - rects[i].x1;
                const int h = rects[i].y2 - rects[i].y1;
                if (w > 0 && h > 0) {
                    glScissor(rects[i].x1, rects[i].y1, w, h);
                    glClear(GL_COLOR_BUFFER_BIT);
                }
            }
        }

        [[nodiscard]] float gamma22_channel_to_linear(float v) noexcept {
            return std::pow(std::clamp(v, 0.0f, 1.0f), 2.2f);
        }

        [[nodiscard]] std::array<float, 4> to_pass_color(const wlr_render_color& c, bool use_linear) noexcept {
            float r = c.r;
            float g = c.g;
            float b = c.b;
            const float a = c.a;
            if (use_linear && a > 1e-5f) {
                r = gamma22_channel_to_linear(r / a) * a;
                g = gamma22_channel_to_linear(g / a) * a;
                b = gamma22_channel_to_linear(b / a) * a;
            }
            return {r, g, b, a};
        }

        [[nodiscard]] bool is_round_clip_active(const RoundClip* round_clip) noexcept {
            return round_clip && round_clip->radius > 0.0f && round_clip->box.width > 0 && round_clip->box.height > 0;
        }

        struct RoundedBoxMetrics {
            float cx = 0.0f;
            float cy = 0.0f;
            float hw = 0.0f;
            float hh = 0.0f;
            float radius = 0.0f;
        };

        [[nodiscard]] RoundedBoxMetrics make_rounded_box_metrics(const wlr_box& box, float radius) noexcept {
            const float hw = std::max(0.0f, static_cast<float>(box.width) * 0.5f);
            const float hh = std::max(0.0f, static_cast<float>(box.height) * 0.5f);
            return {
                .cx = static_cast<float>(box.x) + hw,
                .cy = static_cast<float>(box.y) + hh,
                .hw = hw,
                .hh = hh,
                .radius = std::clamp(radius, 0.0f, std::min(hw, hh)),
            };
        }

        void upload_round_clip_uniforms(GLint u_center, GLint u_half, GLint u_radius, GLint u_power,
                                        const RoundClip* round_clip) noexcept {
            if (!is_round_clip_active(round_clip)) {
                glUniform1f(u_radius, 0.0f);
                return;
            }
            const float half_w = (static_cast<float>(round_clip->box.width) * 0.5f) + round_clip->expand;
            const float half_h = (static_cast<float>(round_clip->box.height) * 0.5f) + round_clip->expand;
            const float cx = static_cast<float>(round_clip->box.x) + (static_cast<float>(round_clip->box.width) * 0.5f);
            const float cy =
                static_cast<float>(round_clip->box.y) + (static_cast<float>(round_clip->box.height) * 0.5f);
            const float radius = std::clamp(round_clip->radius + round_clip->expand, 0.0f, std::min(half_w, half_h));
            const float power = std::clamp(round_clip->power, 1.0f, 10.0f);
            glUniform2f(u_center, cx, cy);
            glUniform2f(u_half, half_w, half_h);
            glUniform1f(u_radius, radius);
            glUniform1f(u_power, power);
        }

        bool impl_submit(wlr_render_pass* wlr_pass) {
            return Pass::from_wlr(wlr_pass)->submit();
        }

        void impl_add_texture(wlr_render_pass* wlr_pass, const wlr_render_texture_options* options) {
            Pass::from_wlr(wlr_pass)->add_texture(*options);
        }

        void impl_add_rect(wlr_render_pass* wlr_pass, const wlr_render_rect_options* options) {
            Pass::from_wlr(wlr_pass)->add_rect(*options);
        }

        constexpr wlr_render_pass_impl k_pass_impl = {
            .submit = impl_submit,
            .add_texture = impl_add_texture,
            .add_rect = impl_add_rect,
        };

    }

    bool draw_textured_quad(Renderer& renderer, const TexQuadParams& params) noexcept {
        if (!params.proj || !params.tex_proj || params.texture == 0) {
            return false;
        }

        const auto& prog =
            (params.target == GL_TEXTURE_EXTERNAL_OES) ? renderer.shaders().tex_oes() : renderer.shaders().tex_2d();
        if (prog.program == 0) {
            return false;
        }

        renderer.bind_vao(renderer.quad_vao());
        renderer.use_program(prog.program);

        glUniformMatrix3fv(prog.u_proj, 1, GL_FALSE, params.proj->data());
        glUniformMatrix3fv(prog.u_tex_proj, 1, GL_FALSE, params.tex_proj->data());
        glUniform1i(prog.u_tex, 0);
        glUniform1f(prog.u_alpha, params.alpha);
        glUniform1i(prog.u_has_alpha, params.has_alpha ? 1 : 0);
        glUniform1i(prog.u_tf, params.tf_code);
        glUniform1i(prog.u_has_color_matrix, params.color_matrix ? 1 : 0);
        if (params.color_matrix) {
            glUniformMatrix3fv(prog.u_color_matrix, 1, GL_FALSE, params.color_matrix->data());
        }
        glUniform1f(prog.u_luminance_mult, params.luminance_mult);
        glUniform1i(prog.u_encode_output, params.encode_output ? 1 : 0);
        upload_round_clip_uniforms(prog.u_round_center, prog.u_round_half, prog.u_round_radius, prog.u_round_power,
                                   params.round_clip);

        glActiveTexture(GL_TEXTURE0);
        glBindTexture(params.target, params.texture);
        glTexParameteri(params.target, GL_TEXTURE_MIN_FILTER, params.filter);
        glTexParameteri(params.target, GL_TEXTURE_MAG_FILTER, params.filter);

        draw_clipped(renderer, params.clip, params.fb_width, params.fb_height);
        glBindTexture(params.target, 0);
        return true;
    }

    Pass::~Pass() {
        ctx_guard.release();
        if (color_transform) {
            wlr_color_transform_unref(color_transform);
        }
        if (signal_timeline) {
            wlr_drm_syncobj_timeline_unref(signal_timeline);
        }
        if (buffer) {
            wlr_buffer_unlock(buffer);
        }
    }

    Pass* Pass::from_wlr(wlr_render_pass* wlr_pass) noexcept {
        if (!wlr_pass || wlr_pass->impl != &k_pass_impl) {
            return nullptr;
        }
        return reinterpret_cast<Pass*>(wlr_pass);
    }

    Pass* Pass::begin(Renderer& renderer, wlr_buffer* buffer, const wlr_buffer_pass_options* options) {
        if (!buffer || buffer->width <= 0 || buffer->height <= 0) {
            return nullptr;
        }

        EglContextGuard ctx_guard = renderer.egl().make_current();
        if (!ctx_guard.is_valid()) {
            return nullptr;
        }

        RenderTarget* target = renderer.get_or_create_target(buffer);
        if (!target) {
            return nullptr;
        }

        auto pass = std::make_unique<Pass>();
        wlr_render_pass_init(&pass->base, &k_pass_impl);
        pass->renderer = &renderer;
        pass->buffer = wlr_buffer_lock(buffer);
        pass->target = target;
        pass->width = buffer->width;
        pass->height = buffer->height;
        pass->ctx_guard = std::move(ctx_guard);

        if (options) {
            if (options->color_transform) {
                if (renderer.shaders().output_encode().program == 0 || !target->ensure_linear_fbo()) {
                    return nullptr;
                }
                pass->color_transform = wlr_color_transform_ref(options->color_transform);
                pass->use_linear = true;
            }
            if (options->signal_timeline) {
                pass->signal_timeline = wlr_drm_syncobj_timeline_ref(options->signal_timeline);
                pass->signal_point = options->signal_point;
            }
        }

        if (!pass->use_linear && target->linear_fbo != 0) {
            target->release_linear_fbo();
        }

        return pass.release();
    }

    void Pass::add_rect(const wlr_render_rect_options& options, const RoundClip* round_clip) {
        if (failed || !renderer || !target) {
            return;
        }

        wlr_box box{};
        wlr_render_rect_options_get_box(&options, buffer, &box);
        if (box.width <= 0 || box.height <= 0) {
            return;
        }

        const bool has_round = is_round_clip_active(round_clip);
        const bool blend =
            (options.blend_mode == WLR_RENDER_BLEND_MODE_PREMULTIPLIED) && (options.color.a < 1.0f || has_round);
        PixmanRegion draw_region;
        if (!prepare_draw_region(use_linear, box, options.clip, width, height, draw_region)) {
            return;
        }

        const auto& prog = renderer->shaders().rect();
        renderer->bind_fbo(use_linear ? target->linear_fbo : target->fbo);
        if (use_linear && (blend || has_round)) {
            clear_uncovered_linear(*renderer, dirty, draw_region);
        }
        renderer->set_viewport(width, height);
        renderer->bind_vao(renderer->quad_vao());
        renderer->use_program(prog.program);
        renderer->set_blend(blend);

        const auto [r, g, b, a] = to_pass_color(options.color, use_linear);

        const Mat3 proj = build_dst_proj(box, width, height);
        glUniformMatrix3fv(prog.u_proj, 1, GL_FALSE, proj.data());
        glUniform4f(prog.u_color, r, g, b, a);
        upload_round_clip_uniforms(prog.u_round_center, prog.u_round_half, prog.u_round_radius, prog.u_round_power,
                                   round_clip);

        draw_clipped(*renderer, options.clip, width, height);
        if (use_linear) {
            pixman_region32_union(dirty.get(), dirty.get(), draw_region.get());
        }
    }

    void Pass::add_border(const BorderOptions& options) {
        if (failed || !renderer || !target) {
            return;
        }
        if (options.outer_box.width <= 0 || options.outer_box.height <= 0 || options.color.a <= 0.0f) {
            return;
        }

        const auto& prog = renderer->shaders().border();
        if (prog.program == 0) {
            return;
        }

        PixmanRegion draw_region;
        if (!prepare_draw_region(use_linear, options.outer_box, options.clip, width, height, draw_region)) {
            return;
        }

        renderer->bind_fbo(use_linear ? target->linear_fbo : target->fbo);
        if (use_linear) {
            clear_uncovered_linear(*renderer, dirty, draw_region);
        }
        renderer->set_viewport(width, height);
        renderer->bind_vao(renderer->quad_vao());
        renderer->use_program(prog.program);
        renderer->set_blend(true);

        const auto [r, g, b, a] = to_pass_color(options.color, use_linear);

        const RoundedBoxMetrics outer = make_rounded_box_metrics(options.outer_box, options.outer_radius);
        const RoundedBoxMetrics inner = make_rounded_box_metrics(options.inner_box, options.inner_radius);

        const Mat3 proj = build_dst_proj(options.outer_box, width, height);
        glUniformMatrix3fv(prog.u_proj, 1, GL_FALSE, proj.data());
        glUniform4f(prog.u_color, r, g, b, a);
        glUniform2f(prog.u_outer_center, outer.cx, outer.cy);
        glUniform2f(prog.u_outer_half, outer.hw, outer.hh);
        glUniform1f(prog.u_outer_radius, outer.radius);
        glUniform2f(prog.u_inner_center, inner.cx, inner.cy);
        glUniform2f(prog.u_inner_half, inner.hw, inner.hh);
        glUniform1f(prog.u_inner_radius, inner.radius);
        glUniform1f(prog.u_round_power, std::clamp(options.power, 1.0f, 10.0f));

        draw_clipped(*renderer, options.clip, width, height);
        if (use_linear) {
            pixman_region32_union(dirty.get(), dirty.get(), draw_region.get());
        }
    }

    void Pass::add_shadow(const ShadowOptions& options) {
        if (failed || !renderer || !target) {
            return;
        }
        if (options.outer_box.width <= 0 || options.outer_box.height <= 0 || options.caster_box.width <= 0 ||
            options.caster_box.height <= 0 || options.color.a <= 0.0f || options.softness <= 0.0f) {
            return;
        }

        const auto& prog = renderer->shaders().shadow();
        if (prog.program == 0) {
            return;
        }

        PixmanRegion draw_region;
        if (!prepare_draw_region(use_linear, options.outer_box, options.clip, width, height, draw_region)) {
            return;
        }

        renderer->bind_fbo(use_linear ? target->linear_fbo : target->fbo);
        if (use_linear) {
            clear_uncovered_linear(*renderer, dirty, draw_region);
        }
        renderer->set_viewport(width, height);
        renderer->bind_vao(renderer->quad_vao());
        renderer->use_program(prog.program);
        renderer->set_blend(true);

        const auto [r, g, b, a] = to_pass_color(options.color, use_linear);

        const RoundedBoxMetrics caster = make_rounded_box_metrics(options.caster_box, options.caster_radius);
        const RoundedBoxMetrics cutout = make_rounded_box_metrics(options.cutout_box, options.cutout_radius);

        const Mat3 proj = build_dst_proj(options.outer_box, width, height);
        glUniformMatrix3fv(prog.u_proj, 1, GL_FALSE, proj.data());
        glUniform4f(prog.u_color, r, g, b, a);
        glUniform2f(prog.u_caster_center, caster.cx, caster.cy);
        glUniform2f(prog.u_caster_half, caster.hw, caster.hh);
        glUniform1f(prog.u_caster_radius, caster.radius);
        glUniform2f(prog.u_cutout_center, cutout.cx, cutout.cy);
        glUniform2f(prog.u_cutout_half, cutout.hw, cutout.hh);
        glUniform1f(prog.u_cutout_radius, cutout.radius);
        glUniform1f(prog.u_round_power, std::clamp(options.power, 1.0f, 10.0f));
        glUniform1f(prog.u_softness, options.softness);

        draw_clipped(*renderer, options.clip, width, height);
        if (use_linear) {
            pixman_region32_union(dirty.get(), dirty.get(), draw_region.get());
        }
    }

    void Pass::add_texture(const wlr_render_texture_options& options, const RoundClip* round_clip) {
        if (failed || !renderer || !target) {
            return;
        }

        auto* tex = Texture::from_wlr(options.texture);
        const GLuint gl_tex = tex ? tex->gl_tex() : 0;
        if (!tex || gl_tex == 0 || tex->base.width == 0 || tex->base.height == 0) {
            return;
        }

        wlr_fbox src{};
        wlr_box dst{};
        wlr_render_texture_options_get_src_box(&options, &src);
        wlr_render_texture_options_get_dst_box(&options, &dst);
        if (src.width <= 0.0 || src.height <= 0.0 || dst.width <= 0 || dst.height <= 0) {
            return;
        }

        PixmanRegion draw_region;
        if (!prepare_draw_region(use_linear, dst, options.clip, width, height, draw_region)) {
            return;
        }

        if (options.wait_timeline) {
            const int wait_fd = wlr_drm_syncobj_timeline_export_sync_file(options.wait_timeline, options.wait_point);
            if (wait_fd < 0) {
                log_error("failed to export explicit sync wait fd");
                failed = true;
                return;
            }
            if (!renderer->egl().wait_sync_fd(wait_fd)) {
                log_error("failed to insert EGL wait sync");
                failed = true;
                return;
            }
        }

        tex->ensure_dmabuf_color(options.color_encoding, options.color_range);

        const float alpha = wlr_render_texture_options_get_alpha(&options);
        const bool has_round = is_round_clip_active(round_clip);
        const bool blend = (options.blend_mode == WLR_RENDER_BLEND_MODE_PREMULTIPLIED) &&
                           (tex->has_alpha || alpha < 1.0f || has_round);

        const float lum_mult = options.luminance_multiplier ? *options.luminance_multiplier : 1.0f;
        bool has_color_matrix = false;
        std::array<float, 9> color_matrix{1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f};
        if (options.primaries) {
            wlr_color_primaries srgb{};
            wlr_color_primaries_from_named(&srgb, WLR_COLOR_NAMED_PRIMARIES_SRGB);
            if (!primaries_equal(*options.primaries, srgb)) {
                float row_major[9]{};
                wlr_color_primaries_transform_absolute_colorimetric(options.primaries, &srgb, row_major);
                for (size_t r = 0; r < 3; ++r) {
                    for (size_t c = 0; c < 3; ++c) {
                        color_matrix[(c * 3) + r] = row_major[(r * 3) + c];
                    }
                }
                has_color_matrix = true;
            }
        }

        const bool non_default_tf = (options.transfer_function != 0) &&
                                    (options.transfer_function != WLR_COLOR_TRANSFER_FUNCTION_GAMMA22) &&
                                    (options.transfer_function != WLR_COLOR_TRANSFER_FUNCTION_SRGB);
        const bool needs_color_pipeline = use_linear || non_default_tf || has_color_matrix || (lum_mult != 1.0f);
        const int tf_code = needs_color_pipeline
                                ? shader_tf_code(options.transfer_function != 0 ? options.transfer_function
                                                                                : WLR_COLOR_TRANSFER_FUNCTION_GAMMA22)
                                : 0;

        renderer->bind_fbo(use_linear ? target->linear_fbo : target->fbo);
        if (use_linear && (blend || has_round)) {
            clear_uncovered_linear(*renderer, dirty, draw_region);
        }
        renderer->set_viewport(width, height);
        renderer->set_blend(blend);

        const Mat3 proj = build_dst_proj(dst, width, height);
        const Mat3 tex_proj = build_tex_proj(src, tex->base.width, tex->base.height, options.transform);
        const GLint filter = (options.filter_mode == WLR_SCALE_FILTER_NEAREST) ? GL_NEAREST : GL_LINEAR;

        if (!draw_textured_quad(*renderer, {
                                               .proj = &proj,
                                               .tex_proj = &tex_proj,
                                               .target = tex->target,
                                               .texture = gl_tex,
                                               .filter = filter,
                                               .alpha = alpha,
                                               .has_alpha = tex->has_alpha,
                                               .tf_code = tf_code,
                                               .color_matrix = has_color_matrix ? &color_matrix : nullptr,
                                               .luminance_mult = lum_mult,
                                               .encode_output = !use_linear,
                                               .round_clip = round_clip,
                                               .clip = options.clip,
                                               .fb_width = width,
                                               .fb_height = height,
                                           })) {
            failed = true;
            return;
        }

        if (use_linear) {
            pixman_region32_union(dirty.get(), dirty.get(), draw_region.get());
        }
    }

    bool Pass::submit() {
        bool ok = !failed;

        if (renderer && target) {
            if (ok) {
                if (use_linear && color_transform && dirty.not_empty()) {
                    const GLuint lut_3d = renderer->color_luts().get_or_create(color_transform);
                    const auto& enc = renderer->shaders().output_encode();
                    if (lut_3d != 0 && enc.program != 0) {
                        renderer->bind_fbo(target->fbo);
                        renderer->set_viewport(width, height);
                        renderer->set_blend(false);
                        renderer->bind_vao(renderer->quad_vao());
                        renderer->use_program(enc.program);

                        const Mat3 proj = {2.0f, 0.0f, 0.0f, 0.0f, 2.0f, 0.0f, -1.0f, -1.0f, 1.0f};
                        const Mat3 tex_proj = {1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f};
                        constexpr float dim = static_cast<float>(ColorLutCache::k_lut_dim);
                        glUniformMatrix3fv(enc.u_proj, 1, GL_FALSE, proj.data());
                        glUniformMatrix3fv(enc.u_tex_proj, 1, GL_FALSE, tex_proj.data());
                        glUniform1i(enc.u_tex, 0);
                        glUniform1i(enc.u_lut, 1);
                        glUniform1f(enc.u_lut_scale, (dim - 1.0f) / dim);
                        glUniform1f(enc.u_lut_offset, 0.5f / dim);

                        glActiveTexture(GL_TEXTURE0);
                        glBindTexture(GL_TEXTURE_2D, target->linear_tex);
                        glActiveTexture(GL_TEXTURE1);
                        glBindTexture(GL_TEXTURE_3D, lut_3d);
                        draw_clipped(*renderer, dirty.get(), width, height);
                        glBindTexture(GL_TEXTURE_3D, 0);
                        glActiveTexture(GL_TEXTURE0);
                        glBindTexture(GL_TEXTURE_2D, 0);
                    } else {
                        ok = false;
                    }
                }

                renderer->bind_fbo(target->fbo);

                if (ok && target->is_shm_backing) {
                    void* dst_data = nullptr;
                    uint32_t drm_fmt = 0;
                    size_t stride = 0;
                    if (wlr_buffer_begin_data_ptr_access(buffer, WLR_BUFFER_DATA_PTR_ACCESS_WRITE, &dst_data, &drm_fmt,
                                                         &stride)) {
                        const PixelFormat* fmt = find_pixel_format(drm_fmt);
                        if (fmt && fmt->bytes_per_pixel > 0 && (stride % fmt->bytes_per_pixel) == 0) {
                            while (glGetError() != GL_NO_ERROR) {
                            }
                            glPixelStorei(GL_PACK_ALIGNMENT, 1);
                            glPixelStorei(GL_PACK_ROW_LENGTH, static_cast<GLint>(stride / fmt->bytes_per_pixel));
                            glReadPixels(0, 0, width, height, fmt->gl_format, fmt->gl_type, dst_data);
                            glPixelStorei(GL_PACK_ROW_LENGTH, 0);
                            if (glGetError() != GL_NO_ERROR) {
                                ok = false;
                            }
                        } else {
                            ok = false;
                        }
                        wlr_buffer_end_data_ptr_access(buffer);
                    } else {
                        ok = false;
                    }
                }

                if (ok && signal_timeline) {
                    const int sync_fd = renderer->egl().create_sync_fd();
                    if (sync_fd >= 0) {
                        if (!wlr_drm_syncobj_timeline_import_sync_file(signal_timeline, signal_point, sync_fd)) {
                            ok = false;
                        }
                        close(sync_fd);
                    } else {
                        glFinish();
                        if (!wlr_drm_syncobj_timeline_signal(signal_timeline, signal_point)) {
                            ok = false;
                        }
                    }
                } else {
                    glFlush();
                }
            }

            renderer->bind_fbo(0);
            renderer->check_gpu_reset();
        }

        delete this;
        return ok;
    }

}
