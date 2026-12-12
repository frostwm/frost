#include "frost/config.hpp"
#include "frost/ui/notification.hpp"
#include "frost/ui/overlay.hpp"
#include "frost/ui/render.hpp"

#include <drm_fourcc.h>
#include <gtest/gtest.h>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <optional>
#include <string>
#include <utility>
#include <vector>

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

            const Buffer* recovered = bad_cache.get(2.0f, style);
            ASSERT_NE(recovered, nullptr);
            EXPECT_GT(recovered->logical_width(), 0);

            const TextBoxStyle wider_style{.markup = "Scale Cache — Much Wider Text"};
            const int old_width = a1->logical_width();
            const Buffer* updated = cache.get(1.5f, wider_style);
            ASSERT_NE(updated, nullptr);
            EXPECT_GT(updated->logical_width(), old_width);

            cache.clear();
            const Buffer* after_clear = cache.get(1.5f, style);
            ASSERT_NE(after_clear, nullptr);
        }

        TEST(UiRenderTest, AppliesAsymmetricHorizontalPadding) {
            const Buffer symmetric = render_text_box({.markup = "Config", .padding = 10}, 1.0f);
            const Buffer wider = render_text_box({.markup = "Config", .padding = 10, .padding_x = 24}, 1.0f);
            ASSERT_TRUE(static_cast<bool>(symmetric));
            ASSERT_TRUE(static_cast<bool>(wider));
            EXPECT_EQ(wider.logical_height(), symmetric.logical_height());
            EXPECT_EQ(wider.logical_width(), symmetric.logical_width() + 28);
        }

        TEST(UiRenderTest, RoundsCornersAndInvalidatesScaleCache) {
            auto pixel_alpha = [](const Buffer& buf, int x, int y) -> uint8_t {
                void* data = nullptr;
                uint32_t format = 0;
                size_t stride = 0;
                EXPECT_TRUE(wlr_buffer_begin_data_ptr_access(buf.raw(), WLR_BUFFER_DATA_PTR_ACCESS_READ, &data, &format,
                                                             &stride));
                if (!data) {
                    return 0;
                }
                const auto* ptr = static_cast<const uint8_t*>(data) + (static_cast<size_t>(y) * stride) +
                                  (static_cast<size_t>(x) * sizeof(uint32_t));
                uint32_t pixel = 0;
                std::memcpy(&pixel, ptr, sizeof(pixel));
                wlr_buffer_end_data_ptr_access(buf.raw());
                return static_cast<uint8_t>(pixel >> 24U);
            };

            const TextBoxStyle sharp{.markup = "Rounding", .padding = 16, .border_width = 4, .corner_radius = 0};
            const TextBoxStyle circle{
                .markup = "Rounding",
                .padding = 16,
                .border_width = 4,
                .corner_radius = 12,
                .corner_power = 2.0f,
            };
            const TextBoxStyle squircle{
                .markup = "Rounding",
                .padding = 16,
                .border_width = 4,
                .corner_radius = 12,
                .corner_power = 4.0f,
            };

            const Buffer sanitized = render_text_box(
                {.markup = "Rounding", .corner_radius = -4, .corner_power = std::numeric_limits<float>::quiet_NaN()},
                1.0f);
            EXPECT_TRUE(static_cast<bool>(sanitized));

            ScaleCache cache;
            const Buffer* b1 = cache.get(1.0f, sharp);
            ASSERT_NE(b1, nullptr);
            EXPECT_EQ(pixel_alpha(*b1, 0, 0), 0xFFU);

            const Buffer* b2 = cache.get(1.0f, circle);
            ASSERT_NE(b2, nullptr);
            EXPECT_EQ(cache.get(1.0f, circle), b2);
            EXPECT_EQ(pixel_alpha(*b2, 0, 0), 0x00U);
            EXPECT_EQ(pixel_alpha(*b2, 3, 3), 0x00U);
            EXPECT_EQ(pixel_alpha(*b2, b2->raw()->width / 2, b2->raw()->height / 2), 0xFFU);

            const Buffer* b3 = cache.get(1.0f, squircle);
            ASSERT_NE(b3, nullptr);
            EXPECT_EQ(pixel_alpha(*b3, 0, 0), 0x00U);
            EXPECT_EQ(pixel_alpha(*b3, 3, 3), 0xFFU);
            EXPECT_EQ(pixel_alpha(*b3, b3->raw()->width / 2, b3->raw()->height / 2), 0xFFU);
        }

        TEST(UiNotificationTest, FormatsEscapesAndTruncatesConfigErrorMarkup) {
            const std::vector<ConfigError> empty_errors;
            const std::string fallback = format_config_error_markup(empty_errors);
            EXPECT_EQ(fallback, "Failed to parse the config file.");
            EXPECT_EQ(fallback.find('\n'), std::string::npos);
            EXPECT_TRUE(static_cast<bool>(render_text_box({.markup = fallback}, 1.0f)));

            const std::vector<ConfigError> single_error{
                {.loc = std::nullopt, .message = "  bad <tag> & >value< 'tok'\n\t\x01line2\x7f\xFF  "},
            };
            const std::string single_markup = format_config_error_markup(single_error);
            EXPECT_EQ(single_markup,
                      "<span foreground='#888888'>config —</span> bad &lt;tag&gt; &amp; &gt;value&lt; <span "
                      "face='mono' foreground='#ffffff' bgcolor='#2C2C2C'> tok </span> line2 ?");
            EXPECT_EQ(single_markup.find('\n'), std::string::npos);
            EXPECT_TRUE(static_cast<bool>(render_text_box({.markup = single_markup}, 1.0f)));

            const std::vector<ConfigError> located_error{
                {.loc = kdl::SourceLoc{.line = 82, .column = 5}, .message = "slowdown requires a number argument"},
            };
            const std::string located_markup = format_config_error_markup(located_error);
            EXPECT_EQ(located_markup,
                      "<span foreground='#888888'>config [82:5] —</span> slowdown requires a number argument");
            EXPECT_TRUE(static_cast<bool>(render_text_box({.markup = located_markup}, 1.0f)));

            const std::vector<ConfigError> apostrophe_error{
                {.loc = std::nullopt, .message = "can't parse 'foo'"},
            };
            const std::string apostrophe_markup = format_config_error_markup(apostrophe_error);
            EXPECT_EQ(apostrophe_markup, "<span foreground='#888888'>config —</span> can't parse <span face='mono' "
                                         "foreground='#ffffff' bgcolor='#2C2C2C'> foo </span>");

            const std::vector<ConfigError> blank_error{{.loc = std::nullopt, .message = " \t\r\n "}};
            EXPECT_EQ(format_config_error_markup(blank_error),
                      "<span foreground='#888888'>config —</span> unknown error");

            const std::string exact_line = std::string(120, 'x') + "   ";
            EXPECT_EQ(
                format_config_error_markup(std::vector<ConfigError>{{.loc = std::nullopt, .message = exact_line}}),
                "<span foreground='#888888'>config —</span> " + std::string(120, 'x'));

            const std::string huge_line(10000, 'z');
            EXPECT_EQ(format_config_error_markup(std::vector<ConfigError>{{.loc = std::nullopt, .message = huge_line}}),
                      "<span foreground='#888888'>config —</span> " + std::string(120, 'z') + "...");

            std::string long_utf8(118, 'a');
            long_utf8.append("ééé");
            const std::vector<ConfigError> many_errors{
                {.loc = kdl::SourceLoc{.line = 12, .column = 3}, .message = long_utf8},
                {.loc = std::nullopt, .message = "err 2"},
                {.loc = std::nullopt, .message = "err 3"},
            };
            const std::string many_markup = format_config_error_markup(many_errors);
            EXPECT_EQ(many_markup.find('\n'), std::string::npos);
            EXPECT_NE(many_markup.find("config [12:3] —"), std::string::npos);
            EXPECT_NE(many_markup.find("..."), std::string::npos);
            EXPECT_EQ(many_markup.find("err 2"), std::string::npos);
            EXPECT_NE(many_markup.find("(+2 more)"), std::string::npos);
            EXPECT_TRUE(
                static_cast<bool>(render_text_box({.markup = many_markup, .padding = 10, .padding_x = 14}, 1.0f)));
        }

        TEST(UiOverlayTest, FitExtentPreservesFittingSizesAndScalesDownProportionally) {
            EXPECT_EQ(fit_extent(400, 200, 800, 600), (std::pair{400, 200}));
            EXPECT_EQ(fit_extent(400, 200, 200, 200), (std::pair{200, 100}));
            EXPECT_EQ(fit_extent(400, 200, 800, 50), (std::pair{100, 50}));
            EXPECT_EQ(fit_extent(1000, 1, 10, 10), (std::pair{10, 1}));
            EXPECT_EQ(fit_extent(0, -5, 100, 100), (std::pair{1, 1}));
            EXPECT_EQ(fit_extent(300, 150, 0, 100), (std::pair{300, 150}));
        }

    }

}
