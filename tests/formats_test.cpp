#include "frost/render/formats.hpp"

#include <drm_fourcc.h>
#include <gtest/gtest.h>

namespace frost::render {

    namespace {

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

    }

}
