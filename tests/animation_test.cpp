#include "frost/animation.hpp"

#include <gtest/gtest.h>

#include <array>
#include <chrono>
#include <vector>

namespace frost {

    namespace {

        TEST(AnimationHelpersTest, StepDtClampsAndAppliesSlowdown) {
            const TimePoint t0{};
            const TimePoint t_small = t0 + std::chrono::milliseconds(16);
            const TimePoint t_huge = t0 + std::chrono::seconds(5);

            EXPECT_NEAR(step_dt(t0, t_small, 0.1, 1.0), 0.016, 1e-9);
            EXPECT_NEAR(step_dt(t0, t_huge, 0.1, 1.0), 0.1, 1e-9);
            EXPECT_NEAR(step_dt(t0, t_small, 0.1, 2.0), 0.008, 1e-9);
            EXPECT_DOUBLE_EQ(step_dt(t_small, t0, 0.1, 1.0), 0.0);
            EXPECT_NEAR(step_dt(t0, t_small, 0.1, 0.0), 16.0, 1e-6);
        }

        TEST(AnimationHelpersTest, ScaleAndCenterHelpers) {
            EXPECT_DOUBLE_EQ(open_close_scale(-1.0), 0.90);
            EXPECT_DOUBLE_EQ(open_close_scale(0.0), 0.90);
            EXPECT_DOUBLE_EQ(open_close_scale(0.5), 0.95);
            EXPECT_DOUBLE_EQ(open_close_scale(1.0), 1.00);
            EXPECT_DOUBLE_EQ(open_close_scale(2.0), 1.00);

            EXPECT_EQ(scaled_extent(100, 0.9), 90);
            EXPECT_EQ(scaled_extent(1, 0.1), 1);
            EXPECT_EQ(scaled_extent(0, 0.5), 1);

            EXPECT_EQ(center_offset(100, 90), 5);
            EXPECT_EQ(center_offset(100, 100), 0);
        }

        TEST(SpringTest, CriticallyDampedConvergesWithoutOvershoot) {
            Spring spring(0.0, {.stiffness = 800.0, .damping_ratio = 1.0, .pos_epsilon = 0.01, .vel_epsilon = 0.01});
            spring.set_target(100.0);

            spring.advance(0.0);
            spring.advance(-0.016);
            EXPECT_DOUBLE_EQ(spring.value(), 0.0);
            EXPECT_DOUBLE_EQ(spring.velocity(), 0.0);

            double prev = spring.value();
            for (int i = 0; i < 120 && !spring.is_settled(); ++i) {
                spring.advance(1.0 / 60.0);
                EXPECT_GE(spring.value(), prev - 1e-9);
                EXPECT_LE(spring.value(), 100.0 + 1e-6);
                prev = spring.value();
            }

            EXPECT_TRUE(spring.is_settled());
            EXPECT_DOUBLE_EQ(spring.value(), 100.0);
            EXPECT_DOUBLE_EQ(spring.velocity(), 0.0);
        }

        TEST(SpringTest, UnderdampedOvershootsAndSettles) {
            Spring spring(0.0, {.stiffness = 400.0, .damping_ratio = 0.3, .pos_epsilon = 0.05, .vel_epsilon = 0.05});
            spring.set_target(100.0);

            bool overshot = false;
            for (int i = 0; i < 300 && !spring.is_settled(); ++i) {
                spring.advance(1.0 / 60.0);
                if (spring.value() > 105.0) {
                    overshot = true;
                }
            }

            EXPECT_TRUE(overshot);
            EXPECT_TRUE(spring.is_settled());
            EXPECT_DOUBLE_EQ(spring.value(), 100.0);
            EXPECT_DOUBLE_EQ(spring.velocity(), 0.0);
        }

        TEST(SpringTest, OverdampedApproachesMonotonicallyAndSettles) {
            Spring spring(0.0, {.stiffness = 400.0, .damping_ratio = 2.0, .pos_epsilon = 0.05, .vel_epsilon = 0.05});
            spring.set_target(100.0);

            double prev = spring.value();
            for (int i = 0; i < 600 && !spring.is_settled(); ++i) {
                spring.advance(1.0 / 60.0);
                EXPECT_GE(spring.value(), prev - 1e-9);
                EXPECT_LE(spring.value(), 100.0 + 1e-6);
                prev = spring.value();
            }

            EXPECT_TRUE(spring.is_settled());
            EXPECT_DOUBLE_EQ(spring.value(), 100.0);
            EXPECT_DOUBLE_EQ(spring.velocity(), 0.0);
        }

        TEST(SpringTest, ResetClearsVelocityAndSetsTarget) {
            Spring spring(0.0);
            spring.set_target(500.0);
            spring.advance(0.016);
            EXPECT_FALSE(spring.is_settled());

            spring.reset(42.0);
            EXPECT_DOUBLE_EQ(spring.value(), 42.0);
            EXPECT_DOUBLE_EQ(spring.velocity(), 0.0);
            EXPECT_TRUE(spring.is_settled());
        }

        TEST(SpringTest, DownwardTravelConvergesMonotonically) {
            Spring spring(100.0, {.stiffness = 800.0, .damping_ratio = 1.0, .pos_epsilon = 0.01, .vel_epsilon = 0.01});
            spring.set_target(-50.0);

            double prev = spring.value();
            for (int i = 0; i < 120 && !spring.is_settled(); ++i) {
                spring.advance(1.0 / 60.0);
                EXPECT_LE(spring.value(), prev + 1e-9);
                EXPECT_GE(spring.value(), -50.0 - 1e-6);
                prev = spring.value();
            }

            EXPECT_TRUE(spring.is_settled());
            EXPECT_DOUBLE_EQ(spring.value(), -50.0);
            EXPECT_DOUBLE_EQ(spring.velocity(), 0.0);
        }

        TEST(SpringTest, InitialVelocityDeflectsAndReturnsToTarget) {
            Spring spring(0.0, {.stiffness = 400.0, .damping_ratio = 1.0, .pos_epsilon = 0.01, .vel_epsilon = 0.01});
            spring.reset(0.0, 200.0);

            EXPECT_FALSE(spring.is_settled());
            spring.advance(1.0 / 60.0);
            EXPECT_GT(spring.value(), 0.0);

            for (int i = 0; i < 200 && !spring.is_settled(); ++i) {
                spring.advance(1.0 / 60.0);
            }

            EXPECT_TRUE(spring.is_settled());
            EXPECT_DOUBLE_EQ(spring.value(), 0.0);
            EXPECT_DOUBLE_EQ(spring.velocity(), 0.0);
        }

        TEST(SpringTest, AlreadySettledTargetSnapsImmediately) {
            Spring spring(10.0, {.stiffness = 800.0, .damping_ratio = 1.0, .pos_epsilon = 0.1, .vel_epsilon = 0.1});
            spring.reset(10.0, 0.05);
            spring.set_target(10.05);

            EXPECT_TRUE(spring.is_settled());
            spring.advance(1.0 / 60.0);
            EXPECT_DOUBLE_EQ(spring.value(), 10.05);
            EXPECT_DOUBLE_EQ(spring.velocity(), 0.0);
        }

        TEST(WindowAnimationTest, StepsOpenAndMoveSpringsToTargetAndSnaps) {
            WindowAnimation anim;
            const TimePoint t0{};

            EXPECT_FALSE(anim.is_active());
            EXPECT_DOUBLE_EQ(anim.open_progress(), 1.0);

            anim.start_open(t0);
            EXPECT_TRUE(anim.is_opening());
            EXPECT_TRUE(anim.is_active());
            EXPECT_DOUBLE_EQ(anim.open_progress(), 0.0);

            TimePoint now = t0;
            for (int i = 0; i < 120 && anim.is_opening(); ++i) {
                now += std::chrono::milliseconds(16);
                const auto res = anim.step(now, 1.0);
                EXPECT_TRUE(res.opening_changed);
            }
            EXPECT_FALSE(anim.is_opening());
            EXPECT_FALSE(anim.is_active());
            EXPECT_DOUBLE_EQ(anim.open_progress(), 1.0);

            anim.set_base(0, 0);
            anim.set_target(100, -50);
            EXPECT_TRUE(anim.update_move(now));
            EXPECT_TRUE(anim.is_moving());
            EXPECT_FALSE(anim.update_move(now));

            now += std::chrono::milliseconds(16);
            const auto mid = anim.step(now, 1.0);
            EXPECT_TRUE(mid.active);
            EXPECT_FALSE(mid.opening_changed);
            EXPECT_GT(anim.base_x(), 0);
            EXPECT_LT(anim.base_y(), 0);

            anim.set_target(200, 40);
            EXPECT_FALSE(anim.update_move(now));
            for (int i = 0; i < 180 && anim.is_moving(); ++i) {
                now += std::chrono::milliseconds(16);
                static_cast<void>(anim.step(now, 1.0));
            }
            EXPECT_FALSE(anim.is_moving());
            EXPECT_EQ(anim.base_x(), 200);
            EXPECT_EQ(anim.base_y(), 40);

            anim.start_open(now);
            anim.set_target(320, 80);
            EXPECT_TRUE(anim.update_move(now));
            EXPECT_TRUE(anim.snap());
            EXPECT_FALSE(anim.is_active());
            EXPECT_EQ(anim.base_x(), 320);
            EXPECT_EQ(anim.base_y(), 80);
            EXPECT_DOUBLE_EQ(anim.open_progress(), 1.0);
            EXPECT_FALSE(anim.snap());
        }

        [[nodiscard]] double strip_screen_x(const SlideStrip& strip, Workspace* ws) noexcept {
            for (const auto& entry : strip.entries()) {
                if (entry.workspace == ws) {
                    return strip.value() + static_cast<double>(entry.offset);
                }
            }
            return 0.0;
        }

        TEST(SlideStripTest, RapidForwardChainPreservesPositionsVelocityAndPrunesExited) {
            constexpr int span = 1920;
            std::array<int, 3> slots{};
            auto* ws1 = reinterpret_cast<Workspace*>(&slots[0]);
            auto* ws2 = reinterpret_cast<Workspace*>(&slots[1]);
            auto* ws3 = reinterpret_cast<Workspace*>(&slots[2]);

            static std::vector<Workspace*> evicted;
            evicted.clear();
            const auto record_evict = [](Workspace* ws) noexcept { evicted.push_back(ws); };

            SlideStrip strip;
            strip.reset_pair(ws1, ws2, span, -span, static_cast<double>(span), 0.0);
            strip.advance(0.016, record_evict);

            const double ws1_x_before = strip_screen_x(strip, ws1);
            const double ws2_x_before = strip_screen_x(strip, ws2);
            const double vel_before = strip.velocity();
            ASSERT_LT(vel_before, 0.0);
            ASSERT_GT(ws1_x_before, -static_cast<double>(span));
            ASSERT_LT(ws2_x_before, static_cast<double>(span));

            strip.transition(ws2, 2, ws3, 3, span, record_evict);

            EXPECT_EQ(strip.current(), ws3);
            EXPECT_EQ(strip.entries().size(), 3U);
            EXPECT_TRUE(evicted.empty());
            EXPECT_NEAR(strip_screen_x(strip, ws1), ws1_x_before, 1e-6);
            EXPECT_NEAR(strip_screen_x(strip, ws2), ws2_x_before, 1e-6);
            EXPECT_NEAR(strip_screen_x(strip, ws3), ws2_x_before + span, 1e-6);
            EXPECT_DOUBLE_EQ(strip.velocity(), vel_before);

            bool ws1_evicted_mid_slide = false;
            for (int i = 0; i < 180 && !strip.is_settled(); ++i) {
                strip.advance(1.0 / 60.0, record_evict);
                EXPECT_GE(strip.value(), -1e-6);
                if (!strip.is_settled() && evicted.size() == 1U && evicted[0] == ws1) {
                    ws1_evicted_mid_slide = true;
                }
            }

            EXPECT_TRUE(ws1_evicted_mid_slide);
            EXPECT_TRUE(strip.is_settled());
            EXPECT_DOUBLE_EQ(strip.value(), 0.0);
            ASSERT_EQ(evicted.size(), 2U);
            EXPECT_EQ(evicted[0], ws1);
            EXPECT_EQ(evicted[1], ws2);
            ASSERT_EQ(strip.entries().size(), 1U);
            EXPECT_EQ(strip.entries()[0].workspace, ws3);
        }

        TEST(SlideStripTest, ReverseAndOppositeJumpPreservePositionsWithoutOverlap) {
            constexpr int span = 1000;
            std::array<int, 3> slots{};
            auto* ws1 = reinterpret_cast<Workspace*>(&slots[0]);
            auto* ws2 = reinterpret_cast<Workspace*>(&slots[1]);
            auto* ws3 = reinterpret_cast<Workspace*>(&slots[2]);

            SlideStrip immediate_reverse;
            immediate_reverse.reset_pair(ws1, ws2, span, -span, static_cast<double>(span), 0.0);
            immediate_reverse.transition(ws2, 2, ws1, 1, span);
            EXPECT_TRUE(immediate_reverse.is_settled());
            EXPECT_EQ(immediate_reverse.current(), ws1);
            EXPECT_DOUBLE_EQ(immediate_reverse.value(), 0.0);

            SlideStrip strip;
            strip.reset_pair(ws2, ws3, span, -span, static_cast<double>(span), 0.0);
            strip.advance(0.016);

            const double ws2_x_before = strip_screen_x(strip, ws2);
            const double ws3_x_before = strip_screen_x(strip, ws3);

            strip.transition(ws3, 3, ws1, 1, span);
            EXPECT_EQ(strip.current(), ws1);
            EXPECT_EQ(strip.entries().size(), 3U);
            EXPECT_NEAR(strip_screen_x(strip, ws2), ws2_x_before, 1e-6);
            EXPECT_NEAR(strip_screen_x(strip, ws3), ws3_x_before, 1e-6);
            EXPECT_NEAR(strip_screen_x(strip, ws1), ws2_x_before - span, 1e-6);

            const double ws1_x_mid = strip_screen_x(strip, ws1);
            strip.transition(ws1, 1, ws2, 2, span);
            EXPECT_EQ(strip.current(), ws2);
            EXPECT_NEAR(strip_screen_x(strip, ws1), ws1_x_mid, 1e-6);
            EXPECT_NEAR(strip_screen_x(strip, ws2), ws2_x_before, 1e-6);
            EXPECT_NEAR(strip_screen_x(strip, ws3), ws3_x_before, 1e-6);

            for (int i = 0; i < 180 && !strip.is_settled(); ++i) {
                strip.advance(1.0 / 60.0);
            }
            EXPECT_TRUE(strip.is_settled());
            EXPECT_DOUBLE_EQ(strip.value(), 0.0);
        }

        TEST(SlideStripTest, SpanChangeEvictsUnrelatedEntriesAndResetsStrip) {
            std::array<int, 3> slots{};
            auto* ws1 = reinterpret_cast<Workspace*>(&slots[0]);
            auto* ws2 = reinterpret_cast<Workspace*>(&slots[1]);
            auto* ws3 = reinterpret_cast<Workspace*>(&slots[2]);

            static std::vector<Workspace*> evicted;
            evicted.clear();
            const auto record_evict = [](Workspace* ws) noexcept { evicted.push_back(ws); };

            SlideStrip strip;
            strip.reset_pair(ws1, ws2, 1000, -1000, 1000.0, 0.0);
            strip.advance(0.016);
            strip.transition(ws2, 2, ws3, 3, 1920, record_evict);

            EXPECT_EQ(strip.current(), ws3);
            EXPECT_EQ(strip.span(), 1920);
            EXPECT_DOUBLE_EQ(strip.value(), 1920.0);
            EXPECT_EQ(strip.entries().size(), 2U);
            ASSERT_EQ(evicted.size(), 1U);
            EXPECT_EQ(evicted[0], ws1);
        }

    }

}
