#include "frost/animation.hpp"

#include <gtest/gtest.h>

#include <chrono>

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

    }

}
