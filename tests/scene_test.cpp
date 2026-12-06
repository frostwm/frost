#include "frost/scene.hpp"

#include <gtest/gtest.h>

#include <array>

namespace frost {

    namespace {

        constexpr std::array<float, 4> k_opaque{1.0f, 1.0f, 1.0f, 1.0f};

        TEST(BorderTest, UpdatePositionsClipsPremultipliesAndHidesOnInvalidInputs) {
            scene::Tree root(nullptr, nullptr);
            scene::Rect* content = root.create_rect(200, 100, k_opaque);

            Border border;
            border.init(&root);
            ASSERT_EQ(root.children().size(), 2U);
            ASSERT_EQ(root.children().back()->type(), scene::NodeType::Rect);
            auto* border_rect = static_cast<scene::Rect*>(root.children().back());
            EXPECT_FALSE(border_rect->enabled());

            content->raise_to_top();
            EXPECT_EQ(root.children().back(), content);

            const std::array<float, 4> color{0.5f, 0.25f, 1.0f, 0.8f};
            const wlr_box clip{.x = 0, .y = 0, .width = 100, .height = 100};
            border.update(200, 100, 4, color, 0.5f, 8.0f, 2.5f, &clip);

            EXPECT_TRUE(border_rect->enabled());
            EXPECT_EQ(border_rect->x(), -4);
            EXPECT_EQ(border_rect->y(), -4);
            EXPECT_EQ(border_rect->width(), 208);
            EXPECT_EQ(border_rect->height(), 108);
            EXPECT_EQ(border_rect->border_width(), 4);
            EXPECT_FLOAT_EQ(border_rect->corner_radius(), 8.0f);
            EXPECT_FLOAT_EQ(border_rect->corner_power(), 2.5f);
            EXPECT_EQ(root.children().back(), border_rect);

            if (const auto& local_clip = border_rect->clip()) {
                EXPECT_EQ(local_clip->x, 4);
                EXPECT_EQ(local_clip->y, 4);
                EXPECT_EQ(local_clip->width, 100);
                EXPECT_EQ(local_clip->height, 100);
            } else {
                ADD_FAILURE() << "expected border clip to be set";
            }

            EXPECT_FLOAT_EQ(border_rect->color()[0], 0.25f);
            EXPECT_FLOAT_EQ(border_rect->color()[1], 0.125f);
            EXPECT_FLOAT_EQ(border_rect->color()[2], 0.5f);
            EXPECT_FLOAT_EQ(border_rect->color()[3], 0.4f);

            border.hide();
            EXPECT_FALSE(border_rect->enabled());

            border.update(200, 100, 4, color, 1.0f, 0.0f, 2.0f, nullptr);
            EXPECT_TRUE(border_rect->enabled());
            const wlr_box disjoint{.x = 500, .y = 500, .width = 10, .height = 10};
            border.update(200, 100, 4, color, 1.0f, 0.0f, 2.0f, &disjoint);
            EXPECT_FALSE(border_rect->enabled());

            border.update(200, 100, 4, color, 1.0f, 0.0f, 2.0f, nullptr);
            EXPECT_TRUE(border_rect->enabled());
            border.update(200, 100, 0, color, 1.0f, 0.0f, 2.0f, nullptr);
            EXPECT_FALSE(border_rect->enabled());

            border.update(200, 100, 4, color, 1.0f, 0.0f, 2.0f, nullptr);
            EXPECT_TRUE(border_rect->enabled());
            border.update(200, 100, 4, color, 0.0f, 0.0f, 2.0f, nullptr);
            EXPECT_FALSE(border_rect->enabled());
        }

    }

}
