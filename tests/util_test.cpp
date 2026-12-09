#include "frost/util.hpp"

#include <gtest/gtest.h>

#include <memory>
#include <vector>

namespace frost {

    namespace {

        TEST(UtilTest, OutputTransformName) {
            EXPECT_EQ(output_transform_name(WL_OUTPUT_TRANSFORM_NORMAL), "normal");
            EXPECT_EQ(output_transform_name(WL_OUTPUT_TRANSFORM_90), "90");
            EXPECT_EQ(output_transform_name(WL_OUTPUT_TRANSFORM_180), "180");
            EXPECT_EQ(output_transform_name(WL_OUTPUT_TRANSFORM_270), "270");
            EXPECT_EQ(output_transform_name(WL_OUTPUT_TRANSFORM_FLIPPED), "flipped");
            EXPECT_EQ(output_transform_name(WL_OUTPUT_TRANSFORM_FLIPPED_90), "flipped-90");
            EXPECT_EQ(output_transform_name(WL_OUTPUT_TRANSFORM_FLIPPED_180), "flipped-180");
            EXPECT_EQ(output_transform_name(WL_OUTPUT_TRANSFORM_FLIPPED_270), "flipped-270");
        }

        TEST(UtilTest, PrimariesEqualEpsilonBoundary) {
            const wlr_color_primaries a{
                .red = {.x = 0.64f, .y = 0.33f},
                .green = {.x = 0.30f, .y = 0.60f},
                .blue = {.x = 0.15f, .y = 0.06f},
                .white = {.x = 0.3127f, .y = 0.3290f},
            };
            wlr_color_primaries b = a;
            b.red.x += 5e-5f;
            EXPECT_TRUE(primaries_equal(a, b));

            b.red.x = a.red.x + 2e-4f;
            EXPECT_FALSE(primaries_equal(a, b));
        }

        TEST(UtilTest, EraseUniquePtrRemovesBeforeDestroying) {
            struct Item {
                std::vector<std::unique_ptr<Item>>& owner;
                size_t& size_during_dtor;

                Item(std::vector<std::unique_ptr<Item>>& o, size_t& s) : owner(o), size_during_dtor(s) {}
                ~Item() { size_during_dtor = owner.size(); }

                Item(const Item&) = delete;
                Item& operator=(const Item&) = delete;
                Item(Item&&) = delete;
                Item& operator=(Item&&) = delete;
            };

            std::vector<std::unique_ptr<Item>> items;
            size_t size_during_dtor = 999;
            items.push_back(std::make_unique<Item>(items, size_during_dtor));
            items.push_back(std::make_unique<Item>(items, size_during_dtor));
            const Item* first = items[0].get();

            EXPECT_TRUE(erase_unique_ptr(items, first));
            EXPECT_EQ(size_during_dtor, 1U);
            EXPECT_EQ(items.size(), 1U);

            EXPECT_FALSE(erase_unique_ptr(items, first));
        }

        TEST(UtilTest, PixmanRegionManagesLifetimeAndMoves) {
            PixmanRegion empty;
            EXPECT_FALSE(empty.not_empty());

            PixmanRegion negative(0, 0, -5, -10);
            EXPECT_FALSE(negative.not_empty());

            PixmanRegion multi(0, 0, 10, 10);
            pixman_region32_union_rect(multi.get(), multi.get(), 20, 20, 10, 10);
            pixman_region32_union_rect(multi.get(), multi.get(), 40, 40, 10, 10);
            EXPECT_TRUE(multi.not_empty());
            EXPECT_EQ(pixman_region32_n_rects(multi.get()), 3);

            PixmanRegion moved(std::move(multi));
            EXPECT_FALSE(multi.not_empty()); // NOLINT(bugprone-use-after-move)
            EXPECT_EQ(pixman_region32_n_rects(moved.get()), 3);

            PixmanRegion assigned(wlr_box{.x = 1, .y = 2, .width = 3, .height = 4});
            EXPECT_TRUE(assigned.not_empty());
            assigned = std::move(moved);
            EXPECT_FALSE(moved.not_empty()); // NOLINT(bugprone-use-after-move)
            EXPECT_EQ(pixman_region32_n_rects(assigned.get()), 3);
        }

    }

}
