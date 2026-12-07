#include "env.hpp"
#include "frost/render/color.hpp"
#include "frost/render/egl.hpp"
#include "frost/render/formats.hpp"
#include "frost/render/shader.hpp"

#include <drm_fourcc.h>
#include <gtest/gtest.h>

#include <array>
#include <memory>
#include <optional>
#include <vector>

namespace frost::render {

    namespace {

        struct ColorTransformDeleter {
            void operator()(wlr_color_transform* t) const noexcept { wlr_color_transform_unref(t); }
        };

        using UniqueColorTransform = std::unique_ptr<wlr_color_transform, ColorTransformDeleter>;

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
            EXPECT_EQ(shaders.tex_2d().program, 0U);
            EXPECT_EQ(shaders.tex_oes().program, 0U);
            EXPECT_EQ(shaders.output_encode().program, 0U);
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
