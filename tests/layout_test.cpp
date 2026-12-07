#include "frost/layout.hpp"
#include "frost/window.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <unordered_map>
#include <vector>

namespace frost::layout {

    namespace {

        struct alignas(Window) TestWindow {
            [[nodiscard]] Window* handle() noexcept { return reinterpret_cast<Window*>(this); }
        };

        ::testing::AssertionResult boxes_equal(const wlr_box& actual, const wlr_box& expected) {
            if (actual.x == expected.x && actual.y == expected.y && actual.width == expected.width &&
                actual.height == expected.height) {
                return ::testing::AssertionSuccess();
            }
            return ::testing::AssertionFailure()
                   << "actual {" << actual.x << ", " << actual.y << ", " << actual.width << ", " << actual.height
                   << "} != expected {" << expected.x << ", " << expected.y << ", " << expected.width << ", "
                   << expected.height << "}";
        }

        using BoxMap = std::unordered_map<const Window*, wlr_box>;

        BoxMap arrange_boxes(Base& layout, const Context& ctx) {
            const std::vector<Placement> placements = layout.arrange(ctx);
            EXPECT_EQ(placements.size(), ctx.windows.size());
            BoxMap boxes;
            boxes.reserve(placements.size());
            for (const auto& [window, box] : placements) {
                const auto [_, inserted] = boxes.emplace(window, box);
                EXPECT_TRUE(inserted);
            }
            return boxes;
        }

        ::testing::AssertionResult has_box(const BoxMap& boxes, const Window* window, const wlr_box& expected) {
            const auto it = boxes.find(window);
            if (it == boxes.end()) {
                return ::testing::AssertionFailure() << "missing placement for window";
            }
            return boxes_equal(it->second, expected);
        }

        BoxMap arrange_three_dwindle(Base& layout, const LayoutConfig& cfg, const wlr_box& usable, Window* left,
                                     Window* top_right, Window* bot_right) {
            static_cast<void>(layout.arrange({
                .windows = {left, top_right},
                .focus_stack = {left, top_right},
                .usable = usable,
                .config = cfg,
            }));
            return arrange_boxes(layout, {
                                             .windows = {left, top_right, bot_right},
                                             .focus_stack = {top_right, left, bot_right},
                                             .usable = usable,
                                             .config = cfg,
                                         });
        }

        TEST(LayoutMathTest, WorkAreaAppliesOuterGapsAndSmartGaps) {
            LayoutConfig cfg{};
            cfg.gaps.outer = 12;
            cfg.border.width = 3;
            cfg.gaps.smart = false;

            const wlr_box usable{.x = 10, .y = 20, .width = 1920, .height = 1080};

            const WorkArea normal = work_area(usable, cfg, true);
            EXPECT_TRUE(boxes_equal(normal.box, {.x = 22, .y = 32, .width = 1896, .height = 1056}));
            EXPECT_EQ(normal.border_width, 3);

            cfg.gaps.smart = true;
            const WorkArea smart_solo = work_area(usable, cfg, true);
            EXPECT_TRUE(boxes_equal(smart_solo.box, usable));
            EXPECT_EQ(smart_solo.border_width, 0);

            const WorkArea smart_multi = work_area(usable, cfg, false);
            EXPECT_TRUE(boxes_equal(smart_multi.box, {.x = 22, .y = 32, .width = 1896, .height = 1056}));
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
            EXPECT_TRUE(boxes_equal(inset, {.x = 25, .y = 26, .width = 1, .height = 1}));
        }

        TEST(LayoutMathTest, SolitaryBoxCombinesWorkAreaAndInsetBorder) {
            LayoutConfig cfg{};
            cfg.gaps.outer = 10;
            cfg.border.width = 4;
            cfg.gaps.smart = false;

            const wlr_box usable{.x = 0, .y = 30, .width = 1000, .height = 500};
            EXPECT_TRUE(boxes_equal(solitary_box(usable, cfg), {.x = 14, .y = 44, .width = 972, .height = 472}));

            cfg.gaps.smart = true;
            EXPECT_TRUE(boxes_equal(solitary_box(usable, cfg), usable));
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

        TEST(MonocleLayoutTest, ArrangesAllTiledWindowsToSolitaryBox) {
            auto layout = create(Layout::Monocle);
            EXPECT_EQ(layout->mode(), Layout::Monocle);
            EXPECT_TRUE(layout->is_solitary(3));
            EXPECT_TRUE(layout->hides_unfocused());
            EXPECT_FALSE(layout->can_resize(3));

            LayoutConfig cfg{};
            cfg.gaps.outer = 10;
            cfg.border.width = 4;
            cfg.gaps.smart = true;
            const wlr_box usable{.x = 0, .y = 20, .width = 1000, .height = 600};

            TestWindow w1{};
            TestWindow w2{};
            TestWindow w3{};
            const Context ctx{
                .windows = {w1.handle(), w2.handle(), w3.handle()},
                .focus_stack = {w1.handle(), w2.handle(), w3.handle()},
                .usable = usable,
                .config = cfg,
            };

            EXPECT_TRUE(boxes_equal(layout->next_tile_box(ctx), usable));
            const BoxMap boxes = arrange_boxes(*layout, ctx);

            EXPECT_TRUE(has_box(boxes, w1.handle(), usable));
            EXPECT_TRUE(has_box(boxes, w2.handle(), usable));
            EXPECT_TRUE(has_box(boxes, w3.handle(), usable));
        }

        TEST(MonocleLayoutTest, DirectionalNavigationWrapsAndRespectsAdjacentOutputEdges) {
            auto layout = create(Layout::Monocle);
            const LayoutConfig cfg{};
            const wlr_box usable{.x = 0, .y = 20, .width = 1000, .height = 600};

            TestWindow w1{};
            TestWindow w2{};
            TestWindow w3{};
            TestWindow untracked{};
            const Context ctx{
                .windows = {w1.handle(), w2.handle(), w3.handle()},
                .focus_stack = {w1.handle(), w2.handle(), w3.handle()},
                .usable = usable,
                .config = cfg,
            };

            EXPECT_EQ(layout->window_in_direction(ctx, w1.handle(), Direction::Down, false), w2.handle());
            EXPECT_EQ(layout->window_in_direction(ctx, w1.handle(), Direction::Up, false), w3.handle());
            EXPECT_EQ(layout->window_in_direction(ctx, w3.handle(), Direction::Down, false), w1.handle());
            EXPECT_EQ(layout->window_in_direction(ctx, w2.handle(), Direction::Right, false), w3.handle());
            EXPECT_EQ(layout->window_in_direction(ctx, w2.handle(), Direction::Left, false), w1.handle());

            EXPECT_EQ(layout->window_in_direction(ctx, w1.handle(), Direction::Up, true), nullptr);
            EXPECT_EQ(layout->window_in_direction(ctx, w3.handle(), Direction::Down, true), nullptr);
            EXPECT_EQ(layout->window_in_direction(ctx, w2.handle(), Direction::Left, true), nullptr);
            EXPECT_EQ(layout->window_in_direction(ctx, w2.handle(), Direction::Right, true), nullptr);
            EXPECT_EQ(layout->window_in_direction(ctx, w2.handle(), Direction::Down, true), w3.handle());
            EXPECT_EQ(layout->window_in_direction(ctx, w2.handle(), Direction::Up, true), w1.handle());
            EXPECT_EQ(layout->window_in_direction(ctx, untracked.handle(), Direction::Down, false), nullptr);
        }

        TEST(MasterLayoutTest, ArrangesMasterAndStackWithGapsBordersAndNextTileBox) {
            auto layout = create(Layout::Master);
            EXPECT_EQ(layout->mode(), Layout::Master);
            EXPECT_TRUE(layout->is_solitary(1));
            EXPECT_FALSE(layout->is_solitary(2));
            EXPECT_FALSE(layout->hides_unfocused());
            EXPECT_TRUE(layout->can_resize(2));

            LayoutConfig cfg{};
            cfg.gaps.inner = 10;
            cfg.gaps.outer = 10;
            cfg.gaps.smart = true;
            cfg.border.width = 2;
            const wlr_box usable{.x = 0, .y = 0, .width = 1030, .height = 630};

            TestWindow w1{};
            TestWindow w2{};
            TestWindow w3{};

            const Context ctx1{.windows = {w1.handle()}, .focus_stack = {w1.handle()}, .usable = usable, .config = cfg};
            const BoxMap boxes1 = arrange_boxes(*layout, ctx1);
            EXPECT_TRUE(has_box(boxes1, w1.handle(), usable));

            const wlr_box predicted_second = layout->next_tile_box(ctx1);
            const Context ctx2{
                .windows = {w1.handle(), w2.handle()},
                .focus_stack = {w1.handle(), w2.handle()},
                .usable = usable,
                .config = cfg,
            };
            const BoxMap boxes2 = arrange_boxes(*layout, ctx2);

            EXPECT_TRUE(has_box(boxes2, w1.handle(), {.x = 12, .y = 12, .width = 496, .height = 606}));
            EXPECT_TRUE(has_box(boxes2, w2.handle(), {.x = 522, .y = 12, .width = 496, .height = 606}));
            EXPECT_TRUE(has_box(boxes2, w2.handle(), predicted_second));

            const wlr_box predicted_third = layout->next_tile_box(ctx2);
            const Context ctx3{
                .windows = {w1.handle(), w2.handle(), w3.handle()},
                .focus_stack = {w1.handle(), w2.handle(), w3.handle()},
                .usable = usable,
                .config = cfg,
            };
            const BoxMap boxes3 = arrange_boxes(*layout, ctx3);

            EXPECT_TRUE(has_box(boxes3, w1.handle(), {.x = 12, .y = 12, .width = 496, .height = 606}));
            EXPECT_TRUE(has_box(boxes3, w2.handle(), {.x = 522, .y = 12, .width = 496, .height = 296}));
            EXPECT_TRUE(has_box(boxes3, w3.handle(), {.x = 522, .y = 322, .width = 496, .height = 296}));
            EXPECT_TRUE(has_box(boxes3, w3.handle(), predicted_third));
        }

        TEST(MasterLayoutTest, HitTestsTilesAndSkipsSolitaryOrGaps) {
            auto layout = create(Layout::Master);
            LayoutConfig cfg{};
            cfg.gaps.inner = 10;
            cfg.gaps.outer = 10;
            cfg.gaps.smart = true;
            cfg.border.width = 2;
            const wlr_box usable{.x = 0, .y = 0, .width = 1030, .height = 630};

            TestWindow w1{};
            TestWindow w2{};
            TestWindow w3{};

            const Context ctx1{.windows = {w1.handle()}, .focus_stack = {w1.handle()}, .usable = usable, .config = cfg};
            EXPECT_EQ(layout->window_at(ctx1, 500.0, 300.0), nullptr);

            const Context ctx3{
                .windows = {w1.handle(), w2.handle(), w3.handle()},
                .focus_stack = {w1.handle(), w2.handle(), w3.handle()},
                .usable = usable,
                .config = cfg,
            };
            EXPECT_EQ(layout->window_at(ctx3, 100.0, 100.0), w1.handle());
            EXPECT_EQ(layout->window_at(ctx3, 600.0, 100.0), w2.handle());
            EXPECT_EQ(layout->window_at(ctx3, 600.0, 400.0), w3.handle());
            EXPECT_EQ(layout->window_at(ctx3, 515.0, 100.0), nullptr);
        }

        TEST(MasterLayoutTest, DirectionalNavigationUsesFocusStackAndEdgeFlags) {
            auto layout = create(Layout::Master);
            const LayoutConfig cfg{};
            const wlr_box usable{.x = 0, .y = 0, .width = 1000, .height = 600};

            TestWindow m{};
            TestWindow s1{};
            TestWindow s2{};
            const Context ctx{
                .windows = {m.handle(), s1.handle(), s2.handle()},
                .focus_stack = {m.handle(), s2.handle(), s1.handle()},
                .usable = usable,
                .config = cfg,
            };

            EXPECT_EQ(layout->window_in_direction(ctx, m.handle(), Direction::Right, false), s2.handle());
            EXPECT_EQ(layout->window_in_direction(ctx, m.handle(), Direction::Left, false), nullptr);
            EXPECT_EQ(layout->window_in_direction(ctx, m.handle(), Direction::Down, false), s1.handle());
            EXPECT_EQ(layout->window_in_direction(ctx, m.handle(), Direction::Up, false), s2.handle());
            EXPECT_EQ(layout->window_in_direction(ctx, m.handle(), Direction::Down, true), nullptr);

            EXPECT_EQ(layout->window_in_direction(ctx, s1.handle(), Direction::Left, false), m.handle());
            EXPECT_EQ(layout->window_in_direction(ctx, s1.handle(), Direction::Right, false), nullptr);
            EXPECT_EQ(layout->window_in_direction(ctx, s1.handle(), Direction::Down, false), s2.handle());
            EXPECT_EQ(layout->window_in_direction(ctx, s1.handle(), Direction::Up, false), s2.handle());
            EXPECT_EQ(layout->window_in_direction(ctx, s1.handle(), Direction::Up, true), nullptr);
            EXPECT_EQ(layout->window_in_direction(ctx, s2.handle(), Direction::Down, true), nullptr);
        }

        TEST(MasterLayoutTest, SwapTargetAndFloatingFallbackRespectMasterStackStructure) {
            auto layout = create(Layout::Master);
            const LayoutConfig cfg{};
            const wlr_box usable{.x = 0, .y = 0, .width = 1000, .height = 600};

            TestWindow m{};
            TestWindow s1{};
            TestWindow s2{};
            const Context ctx{
                .windows = {m.handle(), s1.handle(), s2.handle()},
                .focus_stack = {m.handle(), s2.handle(), s1.handle()},
                .usable = usable,
                .config = cfg,
            };

            EXPECT_EQ(layout->swap_target_in_direction(ctx, m.handle(), Direction::Right), s2.handle());
            EXPECT_EQ(layout->swap_target_in_direction(ctx, m.handle(), Direction::Down), nullptr);
            EXPECT_EQ(layout->swap_target_in_direction(ctx, s1.handle(), Direction::Left), m.handle());
            EXPECT_EQ(layout->swap_target_in_direction(ctx, s1.handle(), Direction::Up), nullptr);
            EXPECT_EQ(layout->swap_target_in_direction(ctx, s1.handle(), Direction::Down), s2.handle());
            EXPECT_EQ(layout->swap_target_in_direction(ctx, s2.handle(), Direction::Up), s1.handle());

            EXPECT_EQ(layout->floating_fallback(ctx, Direction::Left, s1.handle()), m.handle());
            EXPECT_EQ(layout->floating_fallback(ctx, Direction::Right, s1.handle()), s2.handle());
            EXPECT_EQ(layout->floating_fallback(ctx, Direction::Up, s1.handle()), s1.handle());
        }

        TEST(MasterLayoutTest, MasterResizeAdjustsAndClampsMasterFactor) {
            auto layout = create(Layout::Master);
            const LayoutConfig cfg{};
            const wlr_box usable{.x = 0, .y = 0, .width = 1000, .height = 600};

            TestWindow m{};
            TestWindow s1{};
            TestWindow s2{};
            const Context ctx{
                .windows = {m.handle(), s1.handle(), s2.handle()},
                .focus_stack = {m.handle(), s1.handle(), s2.handle()},
                .usable = usable,
                .config = cfg,
            };
            const BoxMap initial = arrange_boxes(*layout, ctx);

            auto master_resize = layout->begin_resize(ctx, m.handle(), initial.at(m.handle()), 250.0, 300.0);
            ASSERT_NE(master_resize, nullptr);
            EXPECT_EQ(master_resize->edges(), static_cast<uint32_t>(WLR_EDGE_RIGHT));
            EXPECT_TRUE(master_resize->is_valid(ctx));
            EXPECT_TRUE(master_resize->involves_window(m.handle()));
            EXPECT_FALSE(master_resize->involves_window(s1.handle()));

            EXPECT_TRUE(master_resize->update(ctx, 200, 0));
            BoxMap boxes = arrange_boxes(*layout, ctx);
            EXPECT_EQ(boxes.at(m.handle()).width, 700);
            EXPECT_EQ(boxes.at(s1.handle()).width, 300);

            EXPECT_TRUE(master_resize->update(ctx, 10000, 0));
            boxes = arrange_boxes(*layout, ctx);
            EXPECT_EQ(boxes.at(m.handle()).width, 900);
            EXPECT_EQ(boxes.at(s1.handle()).width, 100);
            EXPECT_FALSE(master_resize->update(ctx, 10000, 0));

            EXPECT_TRUE(master_resize->update(ctx, 0, 0));
            boxes = arrange_boxes(*layout, ctx);
            EXPECT_EQ(boxes.at(m.handle()).width, 500);
        }

        TEST(MasterLayoutTest, CornerResizeUpdatesWeightsTracksSwapAndInvalidatesOnRemoval) {
            auto layout = create(Layout::Master);
            const LayoutConfig cfg{};
            const wlr_box usable{.x = 0, .y = 0, .width = 1000, .height = 600};

            TestWindow m{};
            TestWindow s1{};
            TestWindow s2{};
            const Context ctx{
                .windows = {m.handle(), s1.handle(), s2.handle()},
                .focus_stack = {m.handle(), s1.handle(), s2.handle()},
                .usable = usable,
                .config = cfg,
            };
            const BoxMap initial = arrange_boxes(*layout, ctx);

            auto corner_resize = layout->begin_resize(ctx, s1.handle(), initial.at(s1.handle()), 510.0, 290.0);
            ASSERT_NE(corner_resize, nullptr);
            EXPECT_EQ(corner_resize->edges(), static_cast<uint32_t>(WLR_EDGE_LEFT | WLR_EDGE_BOTTOM));
            EXPECT_TRUE(corner_resize->involves_window(s1.handle()));
            EXPECT_TRUE(corner_resize->involves_window(s2.handle()));

            EXPECT_TRUE(corner_resize->update(ctx, -100, 100));
            BoxMap boxes = arrange_boxes(*layout, ctx);
            EXPECT_EQ(boxes.at(m.handle()).width, 400);
            EXPECT_EQ(boxes.at(s1.handle()).height, 400);
            EXPECT_EQ(boxes.at(s2.handle()).height, 200);

            layout->on_windows_swapped(s1.handle(), s2.handle());
            const Context swapped_ctx{
                .windows = {m.handle(), s2.handle(), s1.handle()},
                .focus_stack = {m.handle(), s2.handle(), s1.handle()},
                .usable = usable,
                .config = cfg,
            };
            boxes = arrange_boxes(*layout, swapped_ctx);
            EXPECT_EQ(boxes.at(s2.handle()).height, 400);
            EXPECT_EQ(boxes.at(s1.handle()).height, 200);

            const Context without_s2{
                .windows = {m.handle(), s1.handle()},
                .focus_stack = {m.handle(), s1.handle()},
                .usable = usable,
                .config = cfg,
            };
            EXPECT_FALSE(corner_resize->is_valid(without_s2));
        }

        TEST(MasterLayoutTest, WindowRemovalClearsStackWeightsAndResetsFactorWhenSolitary) {
            auto layout = create(Layout::Master);
            const LayoutConfig cfg{};
            const wlr_box usable{.x = 0, .y = 0, .width = 1000, .height = 600};

            TestWindow m{};
            TestWindow s1{};
            TestWindow s2{};
            TestWindow s3{};
            TestWindow s4{};
            const Context ctx{
                .windows = {m.handle(), s1.handle(), s2.handle()},
                .focus_stack = {m.handle(), s1.handle(), s2.handle()},
                .usable = usable,
                .config = cfg,
            };
            const BoxMap initial = arrange_boxes(*layout, ctx);

            auto corner_resize = layout->begin_resize(ctx, s1.handle(), initial.at(s1.handle()), 510.0, 290.0);
            ASSERT_NE(corner_resize, nullptr);
            ASSERT_TRUE(corner_resize->update(ctx, -100, 100));

            layout->on_window_removed(s2.handle(), 2);
            const Context replaced_stack_ctx{
                .windows = {m.handle(), s1.handle(), s3.handle()},
                .focus_stack = {m.handle(), s1.handle(), s3.handle()},
                .usable = usable,
                .config = cfg,
            };
            BoxMap boxes = arrange_boxes(*layout, replaced_stack_ctx);
            EXPECT_EQ(boxes.at(m.handle()).width, 400);
            EXPECT_EQ(boxes.at(s1.handle()).height, 300);
            EXPECT_EQ(boxes.at(s3.handle()).height, 300);

            layout->on_window_removed(s3.handle(), 2);
            layout->on_window_removed(s1.handle(), 1);
            const Context reset_ctx{
                .windows = {m.handle(), s4.handle()},
                .focus_stack = {m.handle(), s4.handle()},
                .usable = usable,
                .config = cfg,
            };
            boxes = arrange_boxes(*layout, reset_ctx);
            EXPECT_EQ(boxes.at(m.handle()).width, 500);
            EXPECT_EQ(boxes.at(s4.handle()).width, 500);
        }

        TEST(DwindleLayoutTest, SplitsLongestAxisRespectsFocusStackAndPredictsNextTileBox) {
            auto layout = create(Layout::Dwindle);
            EXPECT_EQ(layout->mode(), Layout::Dwindle);

            LayoutConfig cfg{};
            cfg.gaps.inner = 10;
            cfg.gaps.outer = 10;
            cfg.gaps.smart = true;
            cfg.border.width = 2;
            const wlr_box usable{.x = 0, .y = 0, .width = 1030, .height = 630};

            TestWindow w1{};
            TestWindow w2{};
            TestWindow w3{};

            const Context ctx1{.windows = {w1.handle()}, .focus_stack = {w1.handle()}, .usable = usable, .config = cfg};
            const BoxMap boxes1 = arrange_boxes(*layout, ctx1);
            EXPECT_TRUE(has_box(boxes1, w1.handle(), usable));

            const wlr_box pred2 = layout->next_tile_box(ctx1);
            const Context ctx2{
                .windows = {w1.handle(), w2.handle()},
                .focus_stack = {w1.handle(), w2.handle()},
                .usable = usable,
                .config = cfg,
            };
            const BoxMap boxes2 = arrange_boxes(*layout, ctx2);
            EXPECT_TRUE(has_box(boxes2, w1.handle(), {.x = 12, .y = 12, .width = 496, .height = 606}));
            EXPECT_TRUE(has_box(boxes2, w2.handle(), {.x = 522, .y = 12, .width = 496, .height = 606}));
            EXPECT_TRUE(has_box(boxes2, w2.handle(), pred2));

            const Context ctx2_focused{
                .windows = {w1.handle(), w2.handle()},
                .focus_stack = {w2.handle(), w1.handle()},
                .usable = usable,
                .config = cfg,
            };
            const wlr_box pred3 = layout->next_tile_box(ctx2_focused);
            const Context ctx3{
                .windows = {w1.handle(), w2.handle(), w3.handle()},
                .focus_stack = {w2.handle(), w1.handle()},
                .usable = usable,
                .config = cfg,
            };
            const BoxMap boxes3 = arrange_boxes(*layout, ctx3);

            EXPECT_TRUE(has_box(boxes3, w1.handle(), {.x = 12, .y = 12, .width = 496, .height = 606}));
            EXPECT_TRUE(has_box(boxes3, w2.handle(), {.x = 522, .y = 12, .width = 496, .height = 296}));
            EXPECT_TRUE(has_box(boxes3, w3.handle(), {.x = 522, .y = 322, .width = 496, .height = 296}));
            EXPECT_TRUE(has_box(boxes3, w3.handle(), pred3));
        }

        TEST(DwindleLayoutTest, PrunesMissingAndRemovedLeavesToCollapseSplits) {
            auto layout = create(Layout::Dwindle);
            LayoutConfig cfg{};
            cfg.gaps.inner = 10;
            cfg.gaps.outer = 10;
            cfg.gaps.smart = true;
            cfg.border.width = 2;
            const wlr_box usable{.x = 0, .y = 0, .width = 1030, .height = 630};

            TestWindow w1{};
            TestWindow w2{};
            TestWindow w3{};
            static_cast<void>(arrange_three_dwindle(*layout, cfg, usable, w1.handle(), w2.handle(), w3.handle()));

            const BoxMap collapsed = arrange_boxes(*layout, {
                                                                .windows = {w1.handle(), w3.handle()},
                                                                .focus_stack = {w1.handle(), w3.handle()},
                                                                .usable = usable,
                                                                .config = cfg,
                                                            });
            EXPECT_TRUE(has_box(collapsed, w1.handle(), {.x = 12, .y = 12, .width = 496, .height = 606}));
            EXPECT_TRUE(has_box(collapsed, w3.handle(), {.x = 522, .y = 12, .width = 496, .height = 606}));

            layout->on_window_removed(w3.handle(), 1);
            const BoxMap solitary = arrange_boxes(*layout, {
                                                               .windows = {w1.handle()},
                                                               .focus_stack = {w1.handle()},
                                                               .usable = usable,
                                                               .config = cfg,
                                                           });
            EXPECT_TRUE(has_box(solitary, w1.handle(), usable));
        }

        TEST(DwindleLayoutTest, HitTestsArrangedLeavesAndReturnsNullOutside) {
            auto layout = create(Layout::Dwindle);
            const LayoutConfig cfg{};
            const wlr_box usable{.x = 0, .y = 0, .width = 1000, .height = 600};

            TestWindow left{};
            TestWindow top_right{};
            TestWindow bot_right{};
            static_cast<void>(
                arrange_three_dwindle(*layout, cfg, usable, left.handle(), top_right.handle(), bot_right.handle()));

            const Context ctx{
                .windows = {left.handle(), top_right.handle(), bot_right.handle()},
                .focus_stack = {left.handle(), top_right.handle(), bot_right.handle()},
                .usable = usable,
                .config = cfg,
            };

            EXPECT_EQ(layout->window_at(ctx, 200.0, 300.0), left.handle());
            EXPECT_EQ(layout->window_at(ctx, 700.0, 100.0), top_right.handle());
            EXPECT_EQ(layout->window_at(ctx, 700.0, 500.0), bot_right.handle());
            EXPECT_EQ(layout->window_at(ctx, 1200.0, 100.0), nullptr);
        }

        TEST(DwindleLayoutTest, DirectionalNavigationBreaksTiesUsingFocusStack) {
            auto layout = create(Layout::Dwindle);
            const LayoutConfig cfg{};
            const wlr_box usable{.x = 0, .y = 0, .width = 1000, .height = 600};

            TestWindow left{};
            TestWindow top_right{};
            TestWindow bot_right{};
            static_cast<void>(
                arrange_three_dwindle(*layout, cfg, usable, left.handle(), top_right.handle(), bot_right.handle()));

            const Context ctx{
                .windows = {left.handle(), top_right.handle(), bot_right.handle()},
                .focus_stack = {top_right.handle(), left.handle(), bot_right.handle()},
                .usable = usable,
                .config = cfg,
            };

            EXPECT_EQ(layout->window_in_direction(ctx, left.handle(), Direction::Right, false), top_right.handle());
            EXPECT_EQ(layout->window_in_direction(ctx, left.handle(), Direction::Left, false), nullptr);
            EXPECT_EQ(layout->window_in_direction(ctx, top_right.handle(), Direction::Down, false), bot_right.handle());
            EXPECT_EQ(layout->window_in_direction(ctx, bot_right.handle(), Direction::Up, false), top_right.handle());
            EXPECT_EQ(layout->window_in_direction(ctx, bot_right.handle(), Direction::Left, false), left.handle());

            const Context refocused_ctx{
                .windows = {left.handle(), top_right.handle(), bot_right.handle()},
                .focus_stack = {bot_right.handle(), top_right.handle(), left.handle()},
                .usable = usable,
                .config = cfg,
            };
            EXPECT_EQ(layout->window_in_direction(refocused_ctx, left.handle(), Direction::Right, false),
                      bot_right.handle());
        }

        TEST(DwindleLayoutTest, SwapTargetAndOnWindowsSwappedExchangeLeafPositions) {
            auto layout = create(Layout::Dwindle);
            const LayoutConfig cfg{};
            const wlr_box usable{.x = 0, .y = 0, .width = 1000, .height = 600};

            TestWindow left{};
            TestWindow top_right{};
            TestWindow bot_right{};
            static_cast<void>(
                arrange_three_dwindle(*layout, cfg, usable, left.handle(), top_right.handle(), bot_right.handle()));

            const Context ctx{
                .windows = {left.handle(), top_right.handle(), bot_right.handle()},
                .focus_stack = {bot_right.handle(), top_right.handle(), left.handle()},
                .usable = usable,
                .config = cfg,
            };

            EXPECT_EQ(layout->swap_target_in_direction(ctx, left.handle(), Direction::Right), bot_right.handle());

            layout->on_windows_swapped(left.handle(), bot_right.handle());
            const BoxMap boxes = arrange_boxes(*layout, ctx);
            EXPECT_TRUE(has_box(boxes, bot_right.handle(), {.x = 0, .y = 0, .width = 500, .height = 600}));
            EXPECT_TRUE(has_box(boxes, left.handle(), {.x = 500, .y = 300, .width = 500, .height = 300}));
        }

        TEST(DwindleLayoutTest, ResizeSessionAdjustsSplitsAndInvalidatesOnTreeChange) {
            auto layout = create(Layout::Dwindle);
            const LayoutConfig cfg{};
            const wlr_box usable{.x = 0, .y = 0, .width = 1000, .height = 600};

            TestWindow left{};
            TestWindow top_right{};
            TestWindow bot_right{};
            const BoxMap initial =
                arrange_three_dwindle(*layout, cfg, usable, left.handle(), top_right.handle(), bot_right.handle());

            const Context ctx{
                .windows = {left.handle(), top_right.handle(), bot_right.handle()},
                .focus_stack = {top_right.handle(), left.handle(), bot_right.handle()},
                .usable = usable,
                .config = cfg,
            };

            auto corner_resize =
                layout->begin_resize(ctx, top_right.handle(), initial.at(top_right.handle()), 510.0, 290.0);
            ASSERT_NE(corner_resize, nullptr);
            EXPECT_EQ(corner_resize->edges(), static_cast<uint32_t>(WLR_EDGE_LEFT | WLR_EDGE_BOTTOM));
            EXPECT_TRUE(corner_resize->is_valid(ctx));
            EXPECT_TRUE(corner_resize->involves_window(top_right.handle()));
            EXPECT_FALSE(corner_resize->involves_window(left.handle()));

            EXPECT_TRUE(corner_resize->update(ctx, 100, -60));
            BoxMap boxes = arrange_boxes(*layout, ctx);
            EXPECT_EQ(boxes.at(left.handle()).width, 600);
            EXPECT_EQ(boxes.at(top_right.handle()).width, 400);
            EXPECT_EQ(boxes.at(top_right.handle()).height, 240);
            EXPECT_EQ(boxes.at(bot_right.handle()).height, 360);

            EXPECT_TRUE(corner_resize->update(ctx, -10000, 10000));
            boxes = arrange_boxes(*layout, ctx);
            EXPECT_EQ(boxes.at(left.handle()).width, 100);
            EXPECT_EQ(boxes.at(top_right.handle()).height, 540);
            EXPECT_EQ(boxes.at(bot_right.handle()).height, 60);

            layout->on_windows_swapped(left.handle(), bot_right.handle());
            EXPECT_FALSE(corner_resize->is_valid(ctx));
            EXPECT_FALSE(corner_resize->update(ctx, 0, 0));
            EXPECT_TRUE(corner_resize->involves_window(left.handle()));
        }

        TEST(LayoutEnginesTest, EmptyContextReturnsNoPlacementsAndSolitaryNextBox) {
            LayoutConfig cfg{};
            cfg.gaps.outer = 10;
            cfg.border.width = 4;
            cfg.gaps.smart = false;
            const wlr_box usable{.x = 0, .y = 20, .width = 1000, .height = 600};
            const Context empty{.windows = {}, .focus_stack = {}, .usable = usable, .config = cfg};
            const wlr_box expected = solitary_box(usable, cfg);

            for (const Layout mode : {Layout::Monocle, Layout::Master, Layout::Dwindle}) {
                auto layout = create(mode);
                EXPECT_TRUE(layout->arrange(empty).empty());
                EXPECT_TRUE(boxes_equal(layout->next_tile_box(empty), expected));
                EXPECT_EQ(layout->window_in_direction(empty, nullptr, Direction::Right, false), nullptr);
                EXPECT_EQ(layout->window_at(empty, 500.0, 300.0), nullptr);
                EXPECT_EQ(layout->begin_resize(empty, nullptr, {}, 500.0, 300.0), nullptr);
            }
        }

    }

}
