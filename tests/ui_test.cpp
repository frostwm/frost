#include "frost/ui/render.hpp"

#include <drm_fourcc.h>
#include <gtest/gtest.h>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <utility>

namespace frost::ui {

    namespace {

        TEST(UiRenderTest, RejectsEmptyMarkupAndAcceptsFallbackStyles) {
            const Buffer empty = render_text_box({.markup = ""}, 1.0f);
            EXPECT_FALSE(static_cast<bool>(empty));
            EXPECT_EQ(empty.raw(), nullptr);
            EXPECT_EQ(empty.logical_width(), 0);
            EXPECT_EQ(empty.logical_height(), 0);

            const Buffer rendered = render_text_box(
                {
                    .markup = "<b>Frost</b>",
                    .font = "",
                    .padding = 12,
                    .border_width = 4,
                    .center_align = true,
                },
                2.0f);
            ASSERT_TRUE(static_cast<bool>(rendered));
            ASSERT_NE(rendered.raw(), nullptr);
            EXPECT_GT(rendered.raw()->width, 0);
            EXPECT_GT(rendered.raw()->height, 0);
            EXPECT_EQ(rendered.logical_width(), static_cast<int>(std::lround(rendered.raw()->width / 2.0)));
            EXPECT_EQ(rendered.logical_height(), static_cast<int>(std::lround(rendered.raw()->height / 2.0)));

            const Buffer null_font =
                render_text_box({.markup = "Null Font", .font = nullptr, .padding = -4, .border_width = -2}, 1.0f);
            EXPECT_TRUE(static_cast<bool>(null_font));
        }

        TEST(UiRenderTest, BufferExposesReadOnlyArgb8888Pixels) {
            const Buffer rendered = render_text_box({.markup = "<b>Frost</b>", .padding = 8}, 1.0f);
            ASSERT_TRUE(static_cast<bool>(rendered));
            ASSERT_NE(rendered.raw(), nullptr);

            void* data = nullptr;
            uint32_t format = 0;
            size_t stride = 0;
            EXPECT_FALSE(wlr_buffer_begin_data_ptr_access(rendered.raw(), WLR_BUFFER_DATA_PTR_ACCESS_WRITE, &data,
                                                          &format, &stride));
            ASSERT_TRUE(wlr_buffer_begin_data_ptr_access(rendered.raw(), WLR_BUFFER_DATA_PTR_ACCESS_READ, &data,
                                                         &format, &stride));
            EXPECT_NE(data, nullptr);
            EXPECT_EQ(format, static_cast<uint32_t>(DRM_FORMAT_ARGB8888));
            EXPECT_GE(stride, static_cast<size_t>(rendered.raw()->width) * 4U);
            wlr_buffer_end_data_ptr_access(rendered.raw());
        }

        TEST(UiRenderTest, BufferMoveAndResetManageOwnership) {
            Buffer rendered = render_text_box({.markup = "<b>Frost</b>", .padding = 8}, 2.0f);
            ASSERT_TRUE(static_cast<bool>(rendered));

            wlr_buffer* raw_ptr = rendered.raw();
            const int lw = rendered.logical_width();
            const int lh = rendered.logical_height();

            Buffer moved(std::move(rendered));
            EXPECT_FALSE(static_cast<bool>(rendered)); // NOLINT(bugprone-use-after-move)
            EXPECT_EQ(moved.raw(), raw_ptr);
            EXPECT_EQ(moved.logical_width(), lw);
            EXPECT_EQ(moved.logical_height(), lh);

            Buffer assigned = render_text_box({.markup = "Old"}, 1.0f);
            ASSERT_TRUE(static_cast<bool>(assigned));
            assigned = std::move(moved);
            EXPECT_FALSE(static_cast<bool>(moved)); // NOLINT(bugprone-use-after-move)
            EXPECT_EQ(assigned.raw(), raw_ptr);
            EXPECT_EQ(assigned.logical_width(), lw);
            EXPECT_EQ(assigned.logical_height(), lh);

            assigned.reset();
            EXPECT_FALSE(static_cast<bool>(assigned));
            EXPECT_EQ(assigned.logical_width(), 0);
            EXPECT_EQ(assigned.logical_height(), 0);
        }

        TEST(UiRenderTest, SanitizesNonFiniteAndExtremeScales) {
            const TextBoxStyle style{.markup = "Test", .padding = 8, .border_width = 0};

            const Buffer nan_buf = render_text_box(style, std::numeric_limits<float>::quiet_NaN());
            const Buffer unit_buf = render_text_box(style, 1.0f);
            ASSERT_TRUE(static_cast<bool>(nan_buf));
            ASSERT_TRUE(static_cast<bool>(unit_buf));
            EXPECT_EQ(nan_buf.raw()->width, unit_buf.raw()->width);
            EXPECT_EQ(nan_buf.raw()->height, unit_buf.raw()->height);

            const Buffer tiny_buf = render_text_box(style, -5.0f);
            const Buffer min_buf = render_text_box(style, 0.1f);
            ASSERT_TRUE(static_cast<bool>(tiny_buf));
            ASSERT_TRUE(static_cast<bool>(min_buf));
            EXPECT_EQ(tiny_buf.raw()->width, min_buf.raw()->width);
            EXPECT_EQ(tiny_buf.raw()->height, min_buf.raw()->height);

            const Buffer huge_buf = render_text_box(style, 50.0f);
            const Buffer max_buf = render_text_box(style, 10.0f);
            ASSERT_TRUE(static_cast<bool>(huge_buf));
            ASSERT_TRUE(static_cast<bool>(max_buf));
            EXPECT_EQ(huge_buf.raw()->width, max_buf.raw()->width);
            EXPECT_EQ(huge_buf.raw()->height, max_buf.raw()->height);
        }

        TEST(UiRenderTest, ScaleCacheReusesEntriesAndHandlesFallbackAndClear) {
            ScaleCache cache;
            const TextBoxStyle style{.markup = "Scale Cache"};

            const Buffer* a1 = cache.get(1.5f, style);
            const Buffer* a2 = cache.get(1.5f, style);
            const Buffer* b1 = cache.get(2.0f, style);
            ASSERT_NE(a1, nullptr);
            EXPECT_EQ(a1, a2);
            ASSERT_NE(b1, nullptr);
            EXPECT_NE(a1, b1);
            EXPECT_GT(b1->raw()->width, a1->raw()->width);

            const Buffer* fallback = cache.get_or_fallback(1.5f, style);
            EXPECT_EQ(fallback, a1);

            const TextBoxStyle bad_style{.markup = ""};
            ScaleCache bad_cache;
            EXPECT_EQ(bad_cache.get(2.0f, bad_style), nullptr);
            EXPECT_EQ(bad_cache.get_or_fallback(2.0f, bad_style), nullptr);
            EXPECT_EQ(bad_cache.get_or_fallback(1.0f, bad_style), nullptr);

            cache.clear();
            const Buffer* after_clear = cache.get(1.5f, style);
            ASSERT_NE(after_clear, nullptr);
        }

    }

}
