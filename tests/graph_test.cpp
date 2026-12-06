#include "frost/scene/graph.hpp"

#include <gtest/gtest.h>

#include <array>
#include <memory>
#include <optional>

namespace frost::scene {

    namespace {

        constexpr std::array<float, 4> k_opaque{1.0f, 1.0f, 1.0f, 1.0f};

        class TrackingAttachment final : public TreeAttachment {
        public:
            explicit TrackingAttachment(int& destroyed_count) : m_destroyed_count(destroyed_count) {}
            ~TrackingAttachment() override { ++m_destroyed_count; }

            TrackingAttachment(const TrackingAttachment&) = delete;
            TrackingAttachment& operator=(const TrackingAttachment&) = delete;
            TrackingAttachment(TrackingAttachment&&) = delete;
            TrackingAttachment& operator=(TrackingAttachment&&) = delete;

        private:
            int& m_destroyed_count;
        };

        TEST(SceneGraphTest, CoordsAccumulateAndRespectEnabledAncestors) {
            Tree root(nullptr, nullptr);
            root.set_position(10, 20);

            Tree* child = root.create_tree();
            child->set_position(30, -5);

            Rect* rect = child->create_rect(50, 40, k_opaque);
            rect->set_position(7, 8);

            int lx = 0;
            int ly = 0;
            EXPECT_TRUE(rect->coords(lx, ly));
            EXPECT_EQ(lx, 47);
            EXPECT_EQ(ly, 23);

            child->set_enabled(false);
            lx = 0;
            ly = 0;
            EXPECT_FALSE(rect->coords(lx, ly));
            EXPECT_EQ(lx, 47);
            EXPECT_EQ(ly, 23);

            child->set_enabled(true);
            rect->set_enabled(false);
            EXPECT_FALSE(rect->coords(lx, ly));
        }

        TEST(SceneGraphTest, ReparentMovesNodeAndRejectsCycles) {
            Tree root(nullptr, nullptr);
            Tree* branch_a = root.create_tree();
            Tree* branch_b = root.create_tree();
            Tree* sub = branch_a->create_tree();

            sub->reparent(branch_b);
            EXPECT_EQ(sub->parent(), branch_b);
            EXPECT_TRUE(branch_a->children().empty());
            ASSERT_EQ(branch_b->children().size(), 1U);
            EXPECT_EQ(branch_b->children()[0], sub);

            branch_b->reparent(branch_b);
            EXPECT_EQ(branch_b->parent(), &root);

            branch_b->reparent(sub);
            EXPECT_EQ(branch_b->parent(), &root);
            EXPECT_EQ(sub->parent(), branch_b);
        }

        TEST(SceneGraphTest, ZOrderRaiseToTopAndPlaceBelow) {
            Tree root(nullptr, nullptr);
            Rect* a = root.create_rect(10, 10, k_opaque);
            Rect* b = root.create_rect(10, 10, k_opaque);
            Rect* c = root.create_rect(10, 10, k_opaque);

            ASSERT_EQ(root.children().size(), 3U);
            EXPECT_EQ(root.children()[0], a);
            EXPECT_EQ(root.children()[1], b);
            EXPECT_EQ(root.children()[2], c);

            a->raise_to_top();
            EXPECT_EQ(root.children()[0], b);
            EXPECT_EQ(root.children()[1], c);
            EXPECT_EQ(root.children()[2], a);

            a->place_below(c);
            EXPECT_EQ(root.children()[0], b);
            EXPECT_EQ(root.children()[1], a);
            EXPECT_EQ(root.children()[2], c);

            Tree other(nullptr, nullptr);
            Rect* foreign = other.create_rect(10, 10, k_opaque);
            a->place_below(a);
            a->place_below(foreign);
            EXPECT_EQ(root.children()[0], b);
            EXPECT_EQ(root.children()[1], a);
            EXPECT_EQ(root.children()[2], c);
        }

        TEST(SceneGraphTest, NodeAtRespectsZOrderDisabledAndUntaggedFilter) {
            Tree root(nullptr, nullptr);
            Tree* tagged_tree = root.create_tree();
            int tag = 1;
            tagged_tree->data = &tag;

            Rect* bottom = tagged_tree->create_rect(100, 100, k_opaque);
            bottom->set_position(10, 20);

            Tree* untagged_tree = root.create_tree();
            Rect* top = untagged_tree->create_rect(50, 50, k_opaque);
            top->set_position(30, 40);

            double sx = 0.0;
            double sy = 0.0;
            EXPECT_EQ(root.node_at(35.0, 45.0, &sx, &sy), top);
            EXPECT_DOUBLE_EQ(sx, 5.0);
            EXPECT_DOUBLE_EQ(sy, 5.0);

            EXPECT_EQ(root.node_at(35.0, 45.0, &sx, &sy, true), bottom);
            EXPECT_DOUBLE_EQ(sx, 25.0);
            EXPECT_DOUBLE_EQ(sy, 25.0);

            untagged_tree->set_enabled(false);
            EXPECT_EQ(root.node_at(35.0, 45.0, &sx, &sy), bottom);

            EXPECT_EQ(root.node_at(5.0, 5.0, &sx, &sy), nullptr);
        }

        TEST(SceneGraphTest, NodeAtRespectsNestedClipsAndRoundClip) {
            Tree root(nullptr, nullptr);
            Tree* outer = root.create_tree();
            outer->set_position(100, 100);
            outer->set_clip(wlr_box{.x = 0, .y = 0, .width = 100, .height = 100});

            Tree* inner = outer->create_tree();
            inner->set_round_clip(RoundClip{
                .box = {.x = 0, .y = 0, .width = 100, .height = 100},
                .radius = 20.0f,
                .power = 2.0f,
            });
            Rect* fill = inner->create_rect(120, 120, k_opaque);

            EXPECT_EQ(root.node_at(150.0, 150.0, nullptr, nullptr), fill);
            EXPECT_EQ(root.node_at(210.0, 150.0, nullptr, nullptr), nullptr);
            EXPECT_EQ(root.node_at(101.0, 101.0, nullptr, nullptr), nullptr);
            EXPECT_EQ(inner->node_at(210.0, 150.0, nullptr, nullptr), nullptr);

            inner->set_round_clip(RoundClip{
                .box = {.x = 0, .y = 0, .width = 100, .height = 100},
                .radius = 10.0f,
                .power = 50.0f,
            });
            if (const auto& rc = inner->round_clip()) {
                EXPECT_FLOAT_EQ(rc->power, 10.0f);
            } else {
                ADD_FAILURE() << "expected round_clip to be set";
            }

            inner->set_round_clip(RoundClip{
                .box = {.x = 0, .y = 0, .width = 100, .height = 100},
                .radius = 0.0f,
                .power = 2.0f,
            });
            EXPECT_FALSE(inner->round_clip().has_value());
        }

        TEST(SceneGraphTest, RectBorderHitTestsRingNotInterior) {
            Tree root(nullptr, nullptr);
            Rect* ring = root.create_rect(100, 100, k_opaque);
            ring->set_border(10, 0.0f, 2.0f);

            EXPECT_EQ(root.node_at(5.0, 50.0, nullptr, nullptr), ring);
            EXPECT_EQ(root.node_at(95.0, 50.0, nullptr, nullptr), ring);
            EXPECT_EQ(root.node_at(50.0, 50.0, nullptr, nullptr), nullptr);
        }

        TEST(SceneGraphTest, DestroyEmitsSignalAndCleansUpAttachmentAndChildren) {
            int destroyed_attachments = 0;
            int destroy_signal_count = 0;

            Tree root(nullptr, nullptr);
            Tree* child = root.create_tree();
            child->set_attachment(std::make_unique<TrackingAttachment>(destroyed_attachments));
            static_cast<void>(child->create_rect(20, 20, k_opaque));

            SignalHook hook{};
            hook.owner = &destroy_signal_count;
            hook.listener.notify = [](wl_listener* listener, void*) {
                auto* h = reinterpret_cast<SignalHook*>(listener);
                ++(*static_cast<int*>(h->owner));
                h->unlink();
            };
            wl_signal_add(child->destroy_signal(), &hook.listener);

            child->set_attachment(std::make_unique<TrackingAttachment>(destroyed_attachments));
            EXPECT_EQ(destroyed_attachments, 1);

            child->destroy();
            EXPECT_EQ(destroy_signal_count, 1);
            EXPECT_EQ(destroyed_attachments, 2);
            EXPECT_TRUE(root.children().empty());
        }

    }

}
