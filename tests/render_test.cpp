#include "env.hpp"
#include "frost/render/color.hpp"
#include "frost/render/egl.hpp"
#include "frost/render/formats.hpp"
#include "frost/render/pass.hpp"
#include "frost/render/renderer.hpp"
#include "frost/render/shader.hpp"
#include "frost/util.hpp"

#include <drm_fourcc.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <type_traits>
#include <utility>
#include <vector>

namespace frost::render {

    namespace {

        struct ColorTransformDeleter {
            void operator()(wlr_color_transform* t) const noexcept { wlr_color_transform_unref(t); }
        };

        struct RendererDeleter {
            void operator()(wlr_renderer* r) const noexcept { wlr_renderer_destroy(r); }
        };

        struct BufferDeleter {
            void operator()(wlr_buffer* b) const noexcept { wlr_buffer_drop(b); }
        };

        struct TextureDeleter {
            void operator()(wlr_texture* t) const noexcept { wlr_texture_destroy(t); }
        };

        using UniqueColorTransform = std::unique_ptr<wlr_color_transform, ColorTransformDeleter>;
        using UniqueRenderer = std::unique_ptr<wlr_renderer, RendererDeleter>;
        using UniqueBuffer = std::unique_ptr<wlr_buffer, BufferDeleter>;
        using UniqueTexture = std::unique_ptr<wlr_texture, TextureDeleter>;

        struct TestShmBuffer {
            static constexpr int k_width = 8;
            static constexpr int k_height = 4;

            wlr_buffer base{};
            size_t stride = 0;
            std::vector<uint8_t> pixels;

            static void impl_destroy(wlr_buffer* wlr_buf) {
                auto* self = reinterpret_cast<TestShmBuffer*>(wlr_buf);
                wlr_buffer_finish(&self->base);
                delete self;
            }

            static bool impl_begin_data_ptr(wlr_buffer* wlr_buf, uint32_t /*flags*/, void** data, uint32_t* format,
                                            size_t* stride_out) {
                auto* self = reinterpret_cast<TestShmBuffer*>(wlr_buf);
                *data = self->pixels.data();
                *format = DRM_FORMAT_ABGR8888;
                *stride_out = self->stride;
                return true;
            }

            static void impl_end_data_ptr(wlr_buffer* /*wlr_buf*/) {}

            [[nodiscard]] std::array<uint8_t, 4> pixel_at(int x, int y) const noexcept {
                const size_t off = (static_cast<size_t>(y) * stride) + (static_cast<size_t>(x) * 4U);
                return {pixels[off], pixels[off + 1U], pixels[off + 2U], pixels[off + 3U]};
            }
        };
        static_assert(std::is_standard_layout_v<TestShmBuffer>);

        constexpr wlr_buffer_impl k_test_shm_buf_impl = {
            .destroy = &TestShmBuffer::impl_destroy,
            .get_dmabuf = nullptr,
            .get_shm = nullptr,
            .begin_data_ptr_access = &TestShmBuffer::impl_begin_data_ptr,
            .end_data_ptr_access = &TestShmBuffer::impl_end_data_ptr,
        };

        [[nodiscard]] std::pair<UniqueBuffer, TestShmBuffer*>
        make_test_shm_buffer(int width = TestShmBuffer::k_width, int height = TestShmBuffer::k_height) {
            auto* raw = new TestShmBuffer();
            raw->stride = static_cast<size_t>(width) * 4U;
            raw->pixels.resize(raw->stride * static_cast<size_t>(height), 0U);
            wlr_buffer_init(&raw->base, &k_test_shm_buf_impl, width, height);
            return {UniqueBuffer(&raw->base), raw};
        }

        UniqueColorTransform make_scale_transform(float scale) {
            const std::array<float, 9> matrix{scale, 0.0f, 0.0f, 0.0f, scale, 0.0f, 0.0f, 0.0f, scale};
            return UniqueColorTransform(wlr_color_transform_init_matrix(matrix.data()));
        }

        class SoftwareGlTest : public ::testing::Test {
        protected:
            void SetUp() override {
                ASSERT_TRUE(m_egl.init(-1));
                ASSERT_TRUE(m_guard.emplace(m_egl.display(), m_egl.context()).is_valid());
            }

            void TearDown() override { m_guard.reset(); }

            test::ScopedEnv m_force_sw{"WLR_RENDERER_FORCE_SOFTWARE", "1"};
            Egl m_egl;
            std::optional<EglContextGuard> m_guard;
        };

        struct GlRenderTarget {
            GLuint tex = 0;
            GLuint fbo = 0;
            GLuint vao = 0;

            GlRenderTarget() = default;
            GlRenderTarget(const GlRenderTarget&) = delete;
            GlRenderTarget& operator=(const GlRenderTarget&) = delete;

            ~GlRenderTarget() {
                glUseProgram(0);
                glBindVertexArray(0);
                glBindFramebuffer(GL_FRAMEBUFFER, 0);
                glBindTexture(GL_TEXTURE_2D, 0);
                if (vao != 0U) {
                    glDeleteVertexArrays(1, &vao);
                }
                if (fbo != 0U) {
                    glDeleteFramebuffers(1, &fbo);
                }
                if (tex != 0U) {
                    glDeleteTextures(1, &tex);
                }
            }

            [[nodiscard]] bool init(int size) {
                glGenTextures(1, &tex);
                glBindTexture(GL_TEXTURE_2D, tex);
                glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, size, size, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
                glGenFramebuffers(1, &fbo);
                glBindFramebuffer(GL_FRAMEBUFFER, fbo);
                glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
                if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != static_cast<GLenum>(GL_FRAMEBUFFER_COMPLETE)) {
                    return false;
                }
                glGenVertexArrays(1, &vao);
                glBindVertexArray(vao);
                glViewport(0, 0, size, size);
                glDisable(GL_BLEND);
                glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
                return true;
            }
        };

        class ShaderCacheTest : public SoftwareGlTest {};
        class ColorLutCacheTest : public SoftwareGlTest {};

        TEST(FormatsTest, FindPixelFormatAndFboFallbacks) {
            const PixelFormat* argb = find_pixel_format(DRM_FORMAT_ARGB8888);
            ASSERT_NE(argb, nullptr);
            EXPECT_TRUE(argb->has_alpha);
            EXPECT_TRUE(argb->requires_bgra_ext);
            EXPECT_EQ(argb->fbo_internal_format(), GL_RGBA8);
            EXPECT_EQ(argb->fbo_format(), static_cast<GLenum>(GL_RGBA));

            const PixelFormat* abgr = find_pixel_format(DRM_FORMAT_ABGR8888);
            ASSERT_NE(abgr, nullptr);
            EXPECT_TRUE(abgr->has_alpha);
            EXPECT_FALSE(abgr->requires_bgra_ext);
            EXPECT_EQ(abgr->fbo_internal_format(), GL_RGBA8);
            EXPECT_EQ(abgr->fbo_format(), static_cast<GLenum>(GL_RGBA));

            const PixelFormat* fp16 = find_pixel_format(DRM_FORMAT_ABGR16161616F);
            ASSERT_NE(fp16, nullptr);
            EXPECT_EQ(fp16->bytes_per_pixel, 8U);
            EXPECT_TRUE(fp16->requires_float_ext);

            const PixelFormat* rgb565 = find_pixel_format(DRM_FORMAT_RGB565);
            ASSERT_NE(rgb565, nullptr);
            EXPECT_EQ(rgb565->bytes_per_pixel, 2U);
            EXPECT_FALSE(rgb565->has_alpha);
            EXPECT_FALSE(rgb565->can_read_pixels);

            EXPECT_EQ(find_pixel_format(DRM_FORMAT_NV12), nullptr);
        }

        TEST(FormatsTest, ExtensionGatingForSupportAndReadPixels) {
            const PixelFormat* argb = find_pixel_format(DRM_FORMAT_ARGB8888);
            const PixelFormat* abgr = find_pixel_format(DRM_FORMAT_ABGR8888);
            const PixelFormat* fp16 = find_pixel_format(DRM_FORMAT_ABGR16161616F);
            const PixelFormat* rgb565 = find_pixel_format(DRM_FORMAT_RGB565);
            ASSERT_NE(argb, nullptr);
            ASSERT_NE(abgr, nullptr);
            ASSERT_NE(fp16, nullptr);
            ASSERT_NE(rgb565, nullptr);

            const GlExtensions none{};
            EXPECT_FALSE(pixel_format_supported(*argb, none));
            EXPECT_FALSE(pixel_format_read_supported(*argb, none));
            EXPECT_TRUE(pixel_format_supported(*abgr, none));
            EXPECT_TRUE(pixel_format_read_supported(*abgr, none));
            EXPECT_FALSE(pixel_format_supported(*fp16, none));
            EXPECT_TRUE(pixel_format_supported(*rgb565, none));
            EXPECT_FALSE(pixel_format_read_supported(*rgb565, none));

            GlExtensions bgra_tex{};
            bgra_tex.ext_texture_format_bgra8888 = true;
            EXPECT_TRUE(pixel_format_supported(*argb, bgra_tex));
            EXPECT_FALSE(pixel_format_read_supported(*argb, bgra_tex));

            bgra_tex.ext_read_format_bgra = true;
            EXPECT_TRUE(pixel_format_read_supported(*argb, bgra_tex));

            GlExtensions half_float{};
            half_float.ext_color_buffer_half_float = true;
            EXPECT_TRUE(pixel_format_supported(*fp16, half_float));
            EXPECT_TRUE(pixel_format_read_supported(*fp16, half_float));

            GlExtensions full_float{};
            full_float.ext_color_buffer_float = true;
            EXPECT_TRUE(pixel_format_supported(*fp16, full_float));
            EXPECT_TRUE(pixel_format_read_supported(*fp16, full_float));
        }

        TEST(FormatsTest, PixelFormatHasAlpha) {
            EXPECT_TRUE(pixel_format_has_alpha(DRM_FORMAT_ARGB8888));
            EXPECT_TRUE(pixel_format_has_alpha(DRM_FORMAT_ABGR8888));
            EXPECT_TRUE(pixel_format_has_alpha(DRM_FORMAT_ABGR2101010));
            EXPECT_FALSE(pixel_format_has_alpha(DRM_FORMAT_XRGB8888));
            EXPECT_FALSE(pixel_format_has_alpha(DRM_FORMAT_XBGR8888));
            EXPECT_FALSE(pixel_format_has_alpha(DRM_FORMAT_RGB565));
            EXPECT_FALSE(pixel_format_has_alpha(DRM_FORMAT_NV12));
            EXPECT_FALSE(pixel_format_has_alpha(DRM_FORMAT_P010));
        }

        TEST(FormatsTest, FormatTableInitPopulatesShmAndRenderFormats) {
            const test::ScopedEnv force_sw("WLR_RENDERER_FORCE_SOFTWARE", "1");

            Egl egl;
            ASSERT_TRUE(egl.init(-1));

            FormatTable table;
            table.init(egl, egl.gl_exts().oes_egl_image_external_essl3);

            EXPECT_TRUE(
                wlr_drm_format_set_has(table.shm_texture_formats(), DRM_FORMAT_ABGR8888, DRM_FORMAT_MOD_INVALID));
            EXPECT_TRUE(
                wlr_drm_format_set_has(table.shm_render_formats(), DRM_FORMAT_ABGR8888, DRM_FORMAT_MOD_INVALID));
            EXPECT_FALSE(table.is_external_only(DRM_FORMAT_ABGR8888, DRM_FORMAT_MOD_INVALID));
        }

        TEST_F(ShaderCacheTest, CompilesAllEmbeddedShadersAndResolvesUniforms) {
            ShaderCache shaders;
            ASSERT_TRUE(shaders.init(m_egl.gl_exts()));

            EXPECT_NE(shaders.rect().program, 0U);
            EXPECT_GE(shaders.rect().u_proj, 0);
            EXPECT_GE(shaders.rect().u_color, 0);
            EXPECT_GE(shaders.rect().u_round_center, 0);
            EXPECT_GE(shaders.rect().u_round_half, 0);
            EXPECT_GE(shaders.rect().u_round_radius, 0);
            EXPECT_GE(shaders.rect().u_round_power, 0);

            EXPECT_NE(shaders.border().program, 0U);
            EXPECT_GE(shaders.border().u_proj, 0);
            EXPECT_GE(shaders.border().u_color, 0);
            EXPECT_GE(shaders.border().u_outer_center, 0);
            EXPECT_GE(shaders.border().u_outer_half, 0);
            EXPECT_GE(shaders.border().u_outer_radius, 0);
            EXPECT_GE(shaders.border().u_inner_center, 0);
            EXPECT_GE(shaders.border().u_inner_half, 0);
            EXPECT_GE(shaders.border().u_inner_radius, 0);
            EXPECT_GE(shaders.border().u_round_power, 0);

            EXPECT_NE(shaders.shadow().program, 0U);
            EXPECT_GE(shaders.shadow().u_proj, 0);
            EXPECT_GE(shaders.shadow().u_color, 0);
            EXPECT_GE(shaders.shadow().u_caster_center, 0);
            EXPECT_GE(shaders.shadow().u_caster_half, 0);
            EXPECT_GE(shaders.shadow().u_caster_radius, 0);
            EXPECT_GE(shaders.shadow().u_cutout_center, 0);
            EXPECT_GE(shaders.shadow().u_cutout_half, 0);
            EXPECT_GE(shaders.shadow().u_cutout_radius, 0);
            EXPECT_GE(shaders.shadow().u_round_power, 0);
            EXPECT_GE(shaders.shadow().u_softness, 0);

            EXPECT_NE(shaders.tex_2d().program, 0U);
            EXPECT_GE(shaders.tex_2d().u_proj, 0);
            EXPECT_GE(shaders.tex_2d().u_tex_proj, 0);
            EXPECT_GE(shaders.tex_2d().u_tex, 0);
            EXPECT_GE(shaders.tex_2d().u_alpha, 0);
            EXPECT_GE(shaders.tex_2d().u_has_alpha, 0);
            EXPECT_GE(shaders.tex_2d().u_tf, 0);
            EXPECT_GE(shaders.tex_2d().u_has_color_matrix, 0);
            EXPECT_GE(shaders.tex_2d().u_color_matrix, 0);
            EXPECT_GE(shaders.tex_2d().u_luminance_mult, 0);
            EXPECT_GE(shaders.tex_2d().u_encode_output, 0);
            EXPECT_GE(shaders.tex_2d().u_round_center, 0);
            EXPECT_GE(shaders.tex_2d().u_round_half, 0);
            EXPECT_GE(shaders.tex_2d().u_round_radius, 0);
            EXPECT_GE(shaders.tex_2d().u_round_power, 0);

            if (m_egl.gl_exts().oes_egl_image_external_essl3) {
                EXPECT_TRUE(shaders.has_tex_oes());
                EXPECT_NE(shaders.tex_oes().program, 0U);
                EXPECT_GE(shaders.tex_oes().u_tex, 0);
            }

            EXPECT_NE(shaders.output_encode().program, 0U);
            EXPECT_GE(shaders.output_encode().u_proj, 0);
            EXPECT_GE(shaders.output_encode().u_tex_proj, 0);
            EXPECT_GE(shaders.output_encode().u_tex, 0);
            EXPECT_GE(shaders.output_encode().u_lut, 0);
            EXPECT_GE(shaders.output_encode().u_lut_scale, 0);
            EXPECT_GE(shaders.output_encode().u_lut_offset, 0);

            shaders.destroy();
            EXPECT_EQ(shaders.rect().program, 0U);
            EXPECT_EQ(shaders.border().program, 0U);
            EXPECT_EQ(shaders.shadow().program, 0U);
            EXPECT_EQ(shaders.tex_2d().program, 0U);
            EXPECT_EQ(shaders.tex_oes().program, 0U);
            EXPECT_EQ(shaders.output_encode().program, 0U);
        }

        TEST_F(ShaderCacheTest, BorderShaderComputesSubtractiveRingCoverage) {
            ShaderCache shaders;
            ASSERT_TRUE(shaders.init(m_egl.gl_exts()));
            const auto& prog = shaders.border();
            ASSERT_NE(prog.program, 0U);

            constexpr int size = 16;
            GlRenderTarget target;
            ASSERT_TRUE(target.init(size));

            const std::array<float, 9> proj{2.0f, 0.0f, 0.0f, 0.0f, 2.0f, 0.0f, -1.0f, -1.0f, 1.0f};
            glUseProgram(prog.program);
            glUniformMatrix3fv(prog.u_proj, 1, GL_FALSE, proj.data());
            glUniform4f(prog.u_color, 1.0f, 1.0f, 1.0f, 1.0f);
            glUniform2f(prog.u_outer_center, 8.0f, 8.0f);
            glUniform2f(prog.u_inner_center, 8.0f, 8.0f);
            glUniform1f(prog.u_round_power, 2.0f);

            std::array<uint8_t, static_cast<size_t>(size) * static_cast<size_t>(size) * 4U> pixels{};

            const auto render_border = [&](float out_half, float out_rad, float in_half, float in_rad) {
                glClear(GL_COLOR_BUFFER_BIT);
                glUniform2f(prog.u_outer_half, out_half, out_half);
                glUniform1f(prog.u_outer_radius, out_rad);
                glUniform2f(prog.u_inner_half, in_half, in_half);
                glUniform1f(prog.u_inner_radius, in_rad);
                glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
                glReadPixels(0, 0, size, size, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
            };

            const auto alpha_at = [&](int x, int y) {
                const size_t idx = (static_cast<size_t>(y) * static_cast<size_t>(size)) + static_cast<size_t>(x);
                return pixels[(idx * 4U) + 3U];
            };

            render_border(6.0f, 3.0f, 6.0f, 3.0f);
            uint8_t max_alpha = 0;
            for (int y = 0; y < size; ++y) {
                for (int x = 0; x < size; ++x) {
                    max_alpha = std::max(max_alpha, alpha_at(x, y));
                }
            }
            EXPECT_EQ(max_alpha, 0U);

            render_border(5.6f, 0.0f, 5.4f, 0.0f);
            EXPECT_NEAR(alpha_at(2, 8), 51, 2);
            EXPECT_EQ(alpha_at(8, 8), 0U);

            render_border(6.0f, 4.0f, 4.0f, 2.0f);
            EXPECT_EQ(alpha_at(2, 8), 255U);
            EXPECT_EQ(alpha_at(8, 8), 0U);
            EXPECT_EQ(alpha_at(2, 2), 0U);

            render_border(6.0f, 3.0f, 0.0f, 0.0f);
            EXPECT_EQ(alpha_at(8, 8), 255U);
        }

        TEST_F(ShaderCacheTest, TexShaderDecodesNormalizedPqWithLuminanceMultiplier) {
            ShaderCache shaders;
            ASSERT_TRUE(shaders.init(m_egl.gl_exts()));
            const auto& prog = shaders.tex_2d();
            ASSERT_NE(prog.program, 0U);

            GlRenderTarget target;
            ASSERT_TRUE(target.init(1));

            struct SrcTexCleanup {
                GLuint id = 0;

                SrcTexCleanup() = default;
                SrcTexCleanup(const SrcTexCleanup&) = delete;
                SrcTexCleanup& operator=(const SrcTexCleanup&) = delete;

                ~SrcTexCleanup() {
                    glBindTexture(GL_TEXTURE_2D, 0);
                    if (id != 0U) {
                        glDeleteTextures(1, &id);
                    }
                }
            } src_tex{};
            glGenTextures(1, &src_tex.id);

            glActiveTexture(GL_TEXTURE0);
            glBindTexture(GL_TEXTURE_2D, src_tex.id);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

            const std::array<float, 9> proj{2.0f, 0.0f, 0.0f, 0.0f, 2.0f, 0.0f, -1.0f, -1.0f, 1.0f};
            const std::array<float, 9> tex_proj{1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f};
            glUseProgram(prog.program);
            glUniformMatrix3fv(prog.u_proj, 1, GL_FALSE, proj.data());
            glUniformMatrix3fv(prog.u_tex_proj, 1, GL_FALSE, tex_proj.data());
            glUniform1i(prog.u_tex, 0);
            glUniform1f(prog.u_alpha, 1.0f);
            glUniform1i(prog.u_has_alpha, 0);
            glUniform1i(prog.u_tf, 3);
            glUniform1i(prog.u_has_color_matrix, 0);
            glUniform1i(prog.u_encode_output, 1);
            glUniform1f(prog.u_round_radius, 0.0f);

            const auto eval_pq = [&](uint8_t pq_val, float lum_mult) {
                const std::array<uint8_t, 4> src_px{pq_val, pq_val, pq_val, 255};
                glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, src_px.data());
                glUniform1f(prog.u_luminance_mult, lum_mult);
                glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
                std::array<uint8_t, 4> out_px{};
                glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, out_px.data());
                return out_px[0];
            };

            constexpr float sdr_mult = 10000.0f / 203.0f;
            EXPECT_NEAR(eval_pq(148, 1.0f), 43, 2);
            EXPECT_NEAR(eval_pq(148, sdr_mult), 255, 2);
            EXPECT_NEAR(eval_pq(130, sdr_mult), 186, 2);
        }

        TEST(PassTest, LinearPassDefersClearsWithoutLeakingPriorFramePixels) {
            const test::ScopedEnv force_sw("WLR_RENDERER_FORCE_SOFTWARE", "1");

            const UniqueRenderer renderer(Renderer::create(nullptr));
            ASSERT_NE(renderer, nullptr);
            ASSERT_TRUE(renderer->features.output_color_transform);

            constexpr int height = TestShmBuffer::k_height;
            const auto [buf, raw_buf] = make_test_shm_buffer();

            const UniqueColorTransform identity = make_scale_transform(1.0f);
            ASSERT_NE(identity, nullptr);
            const wlr_buffer_pass_options pass_opts{
                .timer = nullptr,
                .color_transform = identity.get(),
                .signal_timeline = nullptr,
                .signal_point = 0,
            };

            const auto pixel_at = [&](int x, int y) { return raw_buf->pixel_at(x, y); };

            const wlr_render_rect_options left_red{
                .box = {.x = 0, .y = 0, .width = 4, .height = height},
                .color = {.r = 1.0f, .g = 0.0f, .b = 0.0f, .a = 1.0f},
                .clip = nullptr,
                .blend_mode = WLR_RENDER_BLEND_MODE_NONE,
            };
            const wlr_render_rect_options right_green{
                .box = {.x = 4, .y = 0, .width = 4, .height = height},
                .color = {.r = 0.0f, .g = 1.0f, .b = 0.0f, .a = 1.0f},
                .clip = nullptr,
                .blend_mode = WLR_RENDER_BLEND_MODE_NONE,
            };
            const wlr_render_rect_options left_blue{
                .box = {.x = 0, .y = 0, .width = 4, .height = height},
                .color = {.r = 0.0f, .g = 0.0f, .b = 0.5f, .a = 0.5f},
                .clip = nullptr,
                .blend_mode = WLR_RENDER_BLEND_MODE_PREMULTIPLIED,
            };

            {
                wlr_render_pass* pass = wlr_renderer_begin_buffer_pass(renderer.get(), buf.get(), &pass_opts);
                ASSERT_NE(pass, nullptr);
                wlr_render_pass_add_rect(pass, &left_red);
                wlr_render_pass_add_rect(pass, &right_green);
                ASSERT_TRUE(wlr_render_pass_submit(pass));
            }
            EXPECT_EQ(pixel_at(1, 1), (std::array<uint8_t, 4>{255, 0, 0, 255}));
            EXPECT_EQ(pixel_at(6, 1), (std::array<uint8_t, 4>{0, 255, 0, 255}));

            {
                wlr_render_pass* pass = wlr_renderer_begin_buffer_pass(renderer.get(), buf.get(), &pass_opts);
                ASSERT_NE(pass, nullptr);
                ASSERT_TRUE(wlr_render_pass_submit(pass));
            }
            EXPECT_EQ(pixel_at(1, 1), (std::array<uint8_t, 4>{255, 0, 0, 255}));
            EXPECT_EQ(pixel_at(6, 1), (std::array<uint8_t, 4>{0, 255, 0, 255}));

            {
                wlr_render_pass* pass = wlr_renderer_begin_buffer_pass(renderer.get(), buf.get(), &pass_opts);
                ASSERT_NE(pass, nullptr);
                wlr_render_pass_add_rect(pass, &left_blue);
                ASSERT_TRUE(wlr_render_pass_submit(pass));
            }
            const auto after_blended = pixel_at(1, 1);
            EXPECT_EQ(after_blended[0], 0U);
            EXPECT_EQ(after_blended[1], 0U);
            EXPECT_NEAR(after_blended[2], 128, 2);
            EXPECT_NEAR(after_blended[3], 128, 2);
            EXPECT_EQ(pixel_at(6, 1), (std::array<uint8_t, 4>{0, 255, 0, 255}));

            {
                wlr_render_pass* pass = wlr_renderer_begin_buffer_pass(renderer.get(), buf.get(), &pass_opts);
                ASSERT_NE(pass, nullptr);
                wlr_render_pass_add_rect(pass, &left_red);
                wlr_render_pass_add_rect(pass, &left_blue);
                ASSERT_TRUE(wlr_render_pass_submit(pass));
            }
            const auto blended_over_red = pixel_at(1, 1);
            EXPECT_NEAR(blended_over_red[0], 128, 2);
            EXPECT_EQ(blended_over_red[1], 0U);
            EXPECT_NEAR(blended_over_red[2], 128, 2);
            EXPECT_EQ(blended_over_red[3], 255U);
            EXPECT_EQ(pixel_at(6, 1), (std::array<uint8_t, 4>{0, 255, 0, 255}));
        }

        TEST(PassTest, ExplicitSyncWaitSkipsEmptyClipAndFailsPassOnError) {
            const test::ScopedEnv force_sw("WLR_RENDERER_FORCE_SOFTWARE", "1");

            const UniqueRenderer renderer(Renderer::create(nullptr));
            ASSERT_NE(renderer, nullptr);

            constexpr int width = TestShmBuffer::k_width;
            constexpr int height = TestShmBuffer::k_height;
            const auto [buf, raw_buf] = make_test_shm_buffer();

            const std::array<uint8_t, 4> green_px{0, 255, 0, 255};
            const UniqueTexture green_tex(
                wlr_texture_from_pixels(renderer.get(), DRM_FORMAT_ABGR8888, 4, 1, 1, green_px.data()));
            ASSERT_NE(green_tex, nullptr);

            wlr_drm_syncobj_timeline invalid_timeline{};
            invalid_timeline.drm_fd = -1;

            const wlr_render_rect_options full_red{
                .box = {.x = 0, .y = 0, .width = width, .height = height},
                .color = {.r = 1.0f, .g = 0.0f, .b = 0.0f, .a = 1.0f},
                .clip = nullptr,
                .blend_mode = WLR_RENDER_BLEND_MODE_NONE,
            };

            const wlr_render_texture_options base_tex_opts{
                .texture = green_tex.get(),
                .src_box = {},
                .dst_box = {.x = 0, .y = 0, .width = width, .height = height},
                .alpha = nullptr,
                .clip = nullptr,
                .transform = WL_OUTPUT_TRANSFORM_NORMAL,
                .filter_mode = WLR_SCALE_FILTER_BILINEAR,
                .blend_mode = WLR_RENDER_BLEND_MODE_NONE,
                .transfer_function = WLR_COLOR_TRANSFER_FUNCTION_GAMMA22,
                .primaries = nullptr,
                .color_encoding = WLR_COLOR_ENCODING_NONE,
                .color_range = WLR_COLOR_RANGE_NONE,
                .luminance_multiplier = nullptr,
                .wait_timeline = &invalid_timeline,
                .wait_point = 1,
            };

            {
                wlr_render_pass* pass = wlr_renderer_begin_buffer_pass(renderer.get(), buf.get(), nullptr);
                ASSERT_NE(pass, nullptr);
                wlr_render_pass_add_rect(pass, &full_red);
                ASSERT_TRUE(wlr_render_pass_submit(pass));
            }
            EXPECT_EQ(raw_buf->pixel_at(2, 2), (std::array<uint8_t, 4>{255, 0, 0, 255}));

            {
                const PixmanRegion empty_clip;
                const PixmanRegion disjoint_clip(4, 0, 4, height);

                wlr_render_pass* pass = wlr_renderer_begin_buffer_pass(renderer.get(), buf.get(), nullptr);
                ASSERT_NE(pass, nullptr);

                wlr_render_texture_options empty_opts = base_tex_opts;
                empty_opts.dst_box = {.x = 0, .y = 0, .width = 4, .height = height};
                empty_opts.clip = empty_clip.get();
                wlr_render_pass_add_texture(pass, &empty_opts);

                wlr_render_texture_options disjoint_opts = empty_opts;
                disjoint_opts.clip = disjoint_clip.get();
                wlr_render_pass_add_texture(pass, &disjoint_opts);

                wlr_render_texture_options offscreen_opts = empty_opts;
                offscreen_opts.dst_box = {.x = width, .y = 0, .width = 4, .height = height};
                offscreen_opts.clip = nullptr;
                wlr_render_pass_add_texture(pass, &offscreen_opts);

                EXPECT_TRUE(wlr_render_pass_submit(pass));
            }
            EXPECT_EQ(raw_buf->pixel_at(2, 2), (std::array<uint8_t, 4>{255, 0, 0, 255}));
            EXPECT_EQ(raw_buf->pixel_at(6, 2), (std::array<uint8_t, 4>{255, 0, 0, 255}));

            {
                wlr_render_pass* pass = wlr_renderer_begin_buffer_pass(renderer.get(), buf.get(), nullptr);
                ASSERT_NE(pass, nullptr);

                const wlr_render_rect_options left_blue{
                    .box = {.x = 0, .y = 0, .width = 4, .height = height},
                    .color = {.r = 0.0f, .g = 0.0f, .b = 1.0f, .a = 1.0f},
                    .clip = nullptr,
                    .blend_mode = WLR_RENDER_BLEND_MODE_NONE,
                };
                wlr_render_pass_add_rect(pass, &left_blue);

                wlr_render_pass_add_texture(pass, &base_tex_opts);

                wlr_render_texture_options followup_opts = base_tex_opts;
                followup_opts.wait_timeline = nullptr;
                followup_opts.wait_point = 0;
                wlr_render_pass_add_texture(pass, &followup_opts);

                EXPECT_FALSE(wlr_render_pass_submit(pass));
            }
            EXPECT_EQ(Renderer::from_wlr(renderer.get())->gl_state().fbo, 0U);
            EXPECT_EQ(raw_buf->pixel_at(2, 2), (std::array<uint8_t, 4>{255, 0, 0, 255}));
            EXPECT_EQ(raw_buf->pixel_at(6, 2), (std::array<uint8_t, 4>{255, 0, 0, 255}));

            {
                wlr_render_pass* pass = wlr_renderer_begin_buffer_pass(renderer.get(), buf.get(), nullptr);
                ASSERT_NE(pass, nullptr);
                EXPECT_TRUE(wlr_render_pass_submit(pass));
            }
            EXPECT_EQ(raw_buf->pixel_at(2, 2), (std::array<uint8_t, 4>{0, 0, 255, 255}));
            EXPECT_EQ(raw_buf->pixel_at(6, 2), (std::array<uint8_t, 4>{255, 0, 0, 255}));
        }

        TEST(PassTest, ShadowCutsOutInteriorDecaysSmoothlyAndRespectsLinearPath) {
            const test::ScopedEnv force_sw("WLR_RENDERER_FORCE_SOFTWARE", "1");

            const UniqueRenderer renderer(Renderer::create(nullptr));
            ASSERT_NE(renderer, nullptr);

            constexpr int size = 48;
            const auto [buf, raw_buf] = make_test_shm_buffer(size, size);

            const wlr_render_rect_options white_bg{
                .box = {.x = 0, .y = 0, .width = size, .height = size},
                .color = {.r = 1.0f, .g = 1.0f, .b = 1.0f, .a = 1.0f},
                .clip = nullptr,
                .blend_mode = WLR_RENDER_BLEND_MODE_NONE,
            };

            const ShadowOptions shadow_opts{
                .outer_box = {.x = 0, .y = 0, .width = size, .height = size},
                .caster_box = {.x = 14, .y = 14, .width = 20, .height = 20},
                .cutout_box = {.x = 14, .y = 14, .width = 20, .height = 20},
                .color = {.r = 0.0f, .g = 0.0f, .b = 0.0f, .a = 0.5f},
                .clip = nullptr,
                .caster_radius = 4.0f,
                .cutout_radius = 4.0f,
                .power = 2.0f,
                .softness = 12.0f,
            };

            const auto check_shadow_pass = [&](const wlr_buffer_pass_options* pass_opts) {
                wlr_render_pass* wlr_pass = wlr_renderer_begin_buffer_pass(renderer.get(), buf.get(), pass_opts);
                ASSERT_NE(wlr_pass, nullptr);
                wlr_render_pass_add_rect(wlr_pass, &white_bg);
                Pass::from_wlr(wlr_pass)->add_shadow(shadow_opts);
                ASSERT_TRUE(wlr_render_pass_submit(wlr_pass));

                EXPECT_EQ(raw_buf->pixel_at(24, 24), (std::array<uint8_t, 4>{255, 255, 255, 255}));

                const uint8_t near_edge = raw_buf->pixel_at(34, 24)[0];
                const uint8_t mid_near = raw_buf->pixel_at(36, 24)[0];
                const uint8_t mid_far = raw_buf->pixel_at(39, 24)[0];
                const uint8_t near_tail = raw_buf->pixel_at(43, 24)[0];
                EXPECT_LT(near_edge, mid_near);
                EXPECT_LT(mid_near, mid_far);
                EXPECT_LT(mid_far, near_tail);
                EXPECT_LT(near_tail, 255U);

                EXPECT_EQ(raw_buf->pixel_at(47, 24), (std::array<uint8_t, 4>{255, 255, 255, 255}));
            };

            check_shadow_pass(nullptr);

            const UniqueColorTransform identity = make_scale_transform(1.0f);
            ASSERT_NE(identity, nullptr);
            const wlr_buffer_pass_options linear_opts{
                .timer = nullptr,
                .color_transform = identity.get(),
                .signal_timeline = nullptr,
                .signal_point = 0,
            };
            check_shadow_pass(&linear_opts);

            {
                ShadowOptions offset_opts = shadow_opts;
                offset_opts.caster_box.y += 4;
                offset_opts.power = 3.0f;
                wlr_render_pass* wlr_pass = wlr_renderer_begin_buffer_pass(renderer.get(), buf.get(), nullptr);
                ASSERT_NE(wlr_pass, nullptr);
                wlr_render_pass_add_rect(wlr_pass, &white_bg);
                Pass::from_wlr(wlr_pass)->add_shadow(offset_opts);
                ASSERT_TRUE(wlr_render_pass_submit(wlr_pass));

                EXPECT_EQ(raw_buf->pixel_at(24, 24), (std::array<uint8_t, 4>{255, 255, 255, 255}));
                EXPECT_LT(raw_buf->pixel_at(24, 35)[0], raw_buf->pixel_at(24, 12)[0]);
            }

            {
                ShadowOptions degenerate_opts = shadow_opts;
                degenerate_opts.caster_box = {.x = 24, .y = 24, .width = 0, .height = 0};
                degenerate_opts.cutout_box = {};
                wlr_render_pass* wlr_pass = wlr_renderer_begin_buffer_pass(renderer.get(), buf.get(), nullptr);
                ASSERT_NE(wlr_pass, nullptr);
                wlr_render_pass_add_rect(wlr_pass, &white_bg);
                Pass::from_wlr(wlr_pass)->add_shadow(degenerate_opts);
                ASSERT_TRUE(wlr_render_pass_submit(wlr_pass));

                EXPECT_EQ(raw_buf->pixel_at(24, 24), (std::array<uint8_t, 4>{255, 255, 255, 255}));
            }
        }

        TEST_F(ColorLutCacheTest, CachesTransformsAndClearsCleanly) {
            ColorLutCache cache;
            EXPECT_EQ(cache.get_or_create(nullptr), 0U);

            const UniqueColorTransform transform = make_scale_transform(0.75f);
            ASSERT_NE(transform, nullptr);

            const GLuint first = cache.get_or_create(transform.get());
            ASSERT_NE(first, 0U);
            EXPECT_TRUE(glIsTexture(first));
            EXPECT_EQ(cache.get_or_create(transform.get()), first);

            cache.clear();
            EXPECT_FALSE(glIsTexture(first));

            const GLuint recreated = cache.get_or_create(transform.get());
            ASSERT_NE(recreated, 0U);
            EXPECT_TRUE(glIsTexture(recreated));
            cache.clear();
        }

        TEST_F(ColorLutCacheTest, EvictsLeastRecentlyUsedEntryBeyondCapacity) {
            ColorLutCache cache;

            std::vector<UniqueColorTransform> transforms;
            std::vector<GLuint> textures;
            transforms.reserve(17);
            textures.reserve(17);

            for (int i = 0; i < 16; ++i) {
                transforms.push_back(make_scale_transform(0.5f + (static_cast<float>(i) * 0.02f)));
                ASSERT_NE(transforms.back(), nullptr);
                const GLuint tex = cache.get_or_create(transforms.back().get());
                ASSERT_NE(tex, 0U);
                EXPECT_TRUE(glIsTexture(tex));
                textures.push_back(tex);
            }

            EXPECT_EQ(cache.get_or_create(transforms[0].get()), textures[0]);

            transforms.push_back(make_scale_transform(0.99f));
            ASSERT_NE(transforms.back(), nullptr);
            const GLuint tex17 = cache.get_or_create(transforms.back().get());
            ASSERT_NE(tex17, 0U);
            EXPECT_NE(tex17, textures[0]);
            EXPECT_TRUE(glIsTexture(tex17));

            EXPECT_TRUE(glIsTexture(textures[0]));
            EXPECT_EQ(cache.get_or_create(transforms[0].get()), textures[0]);
            EXPECT_TRUE(tex17 == textures[1] || !glIsTexture(textures[1]));

            const GLuint evicted_recreated = cache.get_or_create(transforms[1].get());
            ASSERT_NE(evicted_recreated, 0U);
            EXPECT_NE(evicted_recreated, tex17);
            EXPECT_TRUE(glIsTexture(evicted_recreated));

            cache.clear();
            EXPECT_FALSE(glIsTexture(textures[0]));
            EXPECT_FALSE(glIsTexture(tex17));
            EXPECT_FALSE(glIsTexture(evicted_recreated));
        }

    }

}
