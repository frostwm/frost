#include "frost/layout.hpp"

#include <gtest/gtest.h>

namespace frost::layout {

    namespace {

        TEST(LayoutMathTest, WorkAreaAppliesOuterGapsAndSmartGaps) {
            LayoutConfig cfg{};
            cfg.gaps.outer = 12;
            cfg.border.width = 3;
            cfg.gaps.smart = false;

            const wlr_box usable{.x = 10, .y = 20, .width = 1920, .height = 1080};

            const WorkArea normal = work_area(usable, cfg, true);
            EXPECT_EQ(normal.box.x, 22);
            EXPECT_EQ(normal.box.y, 32);
            EXPECT_EQ(normal.box.width, 1896);
            EXPECT_EQ(normal.box.height, 1056);
            EXPECT_EQ(normal.border_width, 3);

            cfg.gaps.smart = true;
            const WorkArea smart_solo = work_area(usable, cfg, true);
            EXPECT_EQ(smart_solo.box.x, 10);
            EXPECT_EQ(smart_solo.box.y, 20);
            EXPECT_EQ(smart_solo.box.width, 1920);
            EXPECT_EQ(smart_solo.box.height, 1080);
            EXPECT_EQ(smart_solo.border_width, 0);

            const WorkArea smart_multi = work_area(usable, cfg, false);
            EXPECT_EQ(smart_multi.box.width, 1896);
            EXPECT_EQ(smart_multi.box.height, 1056);
            EXPECT_EQ(smart_multi.border_width, 3);
        }

        TEST(LayoutMathTest, WorkAreaAndInsetBorderClampToAtLeastOneByOne) {
            LayoutConfig cfg{};
            cfg.gaps.outer = 100;
            cfg.border.width = 20;

            const wlr_box tiny{.x = 5, .y = 6, .width = 10, .height = 10};
            const WorkArea area = work_area(tiny, cfg, false);
            EXPECT_EQ(area.box.width, 1);
            EXPECT_EQ(area.box.height, 1);

            const wlr_box inset = inset_border(tiny, 20);
            EXPECT_EQ(inset.x, 25);
            EXPECT_EQ(inset.y, 26);
            EXPECT_EQ(inset.width, 1);
            EXPECT_EQ(inset.height, 1);
        }

        TEST(LayoutMathTest, SolitaryBoxCombinesWorkAreaAndInsetBorder) {
            LayoutConfig cfg{};
            cfg.gaps.outer = 10;
            cfg.border.width = 4;
            cfg.gaps.smart = false;

            const wlr_box usable{.x = 0, .y = 30, .width = 1000, .height = 500};
            const wlr_box box = solitary_box(usable, cfg);
            EXPECT_EQ(box.x, 14);
            EXPECT_EQ(box.y, 44);
            EXPECT_EQ(box.width, 972);
            EXPECT_EQ(box.height, 472);

            cfg.gaps.smart = true;
            const wlr_box smart = solitary_box(usable, cfg);
            EXPECT_EQ(smart.x, 0);
            EXPECT_EQ(smart.y, 30);
            EXPECT_EQ(smart.width, 1000);
            EXPECT_EQ(smart.height, 500);
        }

        TEST(LayoutMathTest, SplitExtentHandlesStandardAndExtremeCases) {
            const SplitSizes even = split_extent(1008, 8, 0.5f);
            EXPECT_EQ(even.avail, 1000);
            EXPECT_EQ(even.first, 500);
            EXPECT_EQ(even.second, 500);

            const SplitSizes low = split_extent(1008, 8, 0.0f);
            EXPECT_EQ(low.first, 50);
            EXPECT_EQ(low.second, 950);

            const SplitSizes high = split_extent(1008, 8, 1.0f);
            EXPECT_EQ(high.first, 950);
            EXPECT_EQ(high.second, 50);

            const SplitSizes small = split_extent(40, 0, 0.0f);
            EXPECT_EQ(small.avail, 40);
            EXPECT_EQ(small.first, 20);
            EXPECT_EQ(small.second, 20);

            const SplitSizes degenerate = split_extent(5, 20, 0.5f);
            EXPECT_EQ(degenerate.avail, 1);
            EXPECT_GE(degenerate.first, 1);
            EXPECT_GE(degenerate.second, 1);
        }

    }

}
