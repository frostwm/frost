#include "frost/scene.hpp"
#include "frost/scene/graph.hpp"

#include <gtest/gtest.h>

#include <array>
#include <memory>
#include <optional>
#include <tuple>
#include <type_traits>
#include <vector>

namespace frost {

    namespace {

        constexpr std::array<float, 4> k_opaque{1.0f, 1.0f, 1.0f, 1.0f};

        class TrackingAttachment final : public scene::TreeAttachment {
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

        struct DummyBuffer {
            wlr_buffer base{};
            bool* destroyed = nullptr;
        };
        static_assert(std::is_standard_layout_v<DummyBuffer>);

        void dummy_buffer_destroy(wlr_buffer* wlr_buf) {
            auto* buf = reinterpret_cast<DummyBuffer*>(wlr_buf);
            wlr_buffer_finish(&buf->base);
            if (buf->destroyed) {
                *buf->destroyed = true;
            }
            delete buf;
        }

        constexpr wlr_buffer_impl k_dummy_buffer_impl{
            .destroy = dummy_buffer_destroy,
            .get_dmabuf = nullptr,
            .get_shm = nullptr,
            .begin_data_ptr_access = nullptr,
            .end_data_ptr_access = nullptr,
        };

        scene::Buffer* add_dummy_buffer(scene::Tree& parent, int width, int height, bool* destroyed = nullptr) {
            auto* raw = new DummyBuffer{};
            raw->destroyed = destroyed;
            wlr_buffer_init(&raw->base, &k_dummy_buffer_impl, width, height);
            scene::Buffer* buf = parent.create_buffer(&raw->base);
            wlr_buffer_drop(&raw->base);
            return buf;
        }

        TEST(SceneGraphTest, CoordsAccumulateAndRespectEnabledAncestors) {
            scene::Tree root(nullptr, nullptr);
            root.set_position(10, 20);

            scene::Tree* child = root.create_tree();
            child->set_position(30, -5);

            scene::Rect* rect = child->create_rect(50, 40, k_opaque);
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
            scene::Tree root(nullptr, nullptr);
            scene::Tree* branch_a = root.create_tree();
            scene::Tree* branch_b = root.create_tree();
            scene::Tree* sub = branch_a->create_tree();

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
            scene::Tree root(nullptr, nullptr);
            scene::Rect* a = root.create_rect(10, 10, k_opaque);
            scene::Rect* b = root.create_rect(10, 10, k_opaque);
            scene::Rect* c = root.create_rect(10, 10, k_opaque);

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

            scene::Tree other(nullptr, nullptr);
            scene::Rect* foreign = other.create_rect(10, 10, k_opaque);
            a->place_below(a);
            a->place_below(foreign);
            EXPECT_EQ(root.children()[0], b);
            EXPECT_EQ(root.children()[1], a);
            EXPECT_EQ(root.children()[2], c);
        }

        TEST(SceneGraphTest, NodeAtRespectsZOrderDisabledAndAcceptsInput) {
            scene::Tree root(nullptr, nullptr);
            scene::Tree* bottom_tree = root.create_tree();

            scene::Rect* bottom = bottom_tree->create_rect(100, 100, k_opaque);
            bottom->set_position(10, 20);

            scene::Tree* top_tree = root.create_tree();
            scene::Rect* top = top_tree->create_rect(50, 50, k_opaque);
            top->set_position(30, 40);

            double sx = 0.0;
            double sy = 0.0;
            EXPECT_EQ(root.node_at(35.0, 45.0, &sx, &sy), top);
            EXPECT_DOUBLE_EQ(sx, 5.0);
            EXPECT_DOUBLE_EQ(sy, 5.0);

            top_tree->set_accepts_input(false);
            EXPECT_EQ(root.node_at(35.0, 45.0, &sx, &sy), bottom);
            EXPECT_DOUBLE_EQ(sx, 25.0);
            EXPECT_DOUBLE_EQ(sy, 25.0);
            EXPECT_EQ(top_tree->node_at(35.0, 45.0, nullptr, nullptr), nullptr);

            top_tree->set_accepts_input(true);
            top->set_accepts_input(false);
            EXPECT_EQ(root.node_at(35.0, 45.0, &sx, &sy), bottom);

            top->set_accepts_input(true);
            top_tree->set_enabled(false);
            EXPECT_EQ(root.node_at(35.0, 45.0, &sx, &sy), bottom);

            EXPECT_EQ(root.node_at(5.0, 5.0, &sx, &sy), nullptr);
        }

        TEST(SceneGraphTest, NodeAtRespectsNestedClipsAndRoundClip) {
            scene::Tree root(nullptr, nullptr);
            scene::Tree* outer = root.create_tree();
            outer->set_position(100, 100);
            outer->set_clip(wlr_box{.x = 0, .y = 0, .width = 100, .height = 100});

            scene::Tree* inner = outer->create_tree();
            inner->set_round_clip(scene::RoundClip{
                .box = {.x = 0, .y = 0, .width = 100, .height = 100},
                .radius = 20.0f,
                .power = 2.0f,
            });
            scene::Rect* fill = inner->create_rect(120, 120, k_opaque);

            EXPECT_EQ(root.node_at(150.0, 150.0, nullptr, nullptr), fill);
            EXPECT_EQ(root.node_at(210.0, 150.0, nullptr, nullptr), nullptr);
            EXPECT_EQ(root.node_at(101.0, 101.0, nullptr, nullptr), nullptr);
            EXPECT_EQ(inner->node_at(210.0, 150.0, nullptr, nullptr), nullptr);
        }

        TEST(SceneGraphTest, RoundClipClampsPowerAndClearsNonPositiveRadius) {
            scene::Tree root(nullptr, nullptr);

            root.set_round_clip(scene::RoundClip{
                .box = {.x = 0, .y = 0, .width = 100, .height = 100},
                .radius = 10.0f,
                .power = 50.0f,
            });
            const auto& clamped = root.round_clip();
            if (!clamped) {
                FAIL() << "expected round_clip to be set";
            }
            EXPECT_FLOAT_EQ(clamped->power, 10.0f);

            root.set_round_clip(scene::RoundClip{
                .box = {.x = 0, .y = 0, .width = 100, .height = 100},
                .radius = 0.0f,
                .power = 2.0f,
            });
            EXPECT_FALSE(root.round_clip().has_value());
        }

        TEST(SceneGraphTest, BorderNodeHitTestsRingNotInterior) {
            scene::Tree root(nullptr, nullptr);
            scene::Border* ring = root.create_border();
            ring->set_size(100, 100);
            ring->set_color(k_opaque);
            ring->set_border(10, 0.0f, 2.0f);

            EXPECT_EQ(root.node_at(5.0, 50.0, nullptr, nullptr), ring);
            EXPECT_EQ(root.node_at(95.0, 50.0, nullptr, nullptr), ring);
            EXPECT_EQ(root.node_at(50.0, 50.0, nullptr, nullptr), nullptr);

            ring->set_border(0, 0.0f, 2.0f);
            EXPECT_EQ(root.node_at(5.0, 50.0, nullptr, nullptr), nullptr);
        }

        TEST(SceneGraphTest, DestroyEmitsSignalAndCleansUpAttachmentAndChildren) {
            int destroyed_attachments = 0;
            int destroy_signal_count = 0;

            scene::Tree root(nullptr, nullptr);
            scene::Tree* child = root.create_tree();
            child->set_attachment(std::make_unique<TrackingAttachment>(destroyed_attachments));
            static_cast<void>(child->create_rect(20, 20, k_opaque));

            WlListener destroy_listener;
            destroy_listener.connect_once(child->destroy_signal(), [&](void*) { ++destroy_signal_count; });

            child->set_attachment(std::make_unique<TrackingAttachment>(destroyed_attachments));
            EXPECT_EQ(destroyed_attachments, 1);

            child->destroy();
            EXPECT_EQ(destroy_signal_count, 1);
            EXPECT_EQ(destroyed_attachments, 2);
            EXPECT_TRUE(root.children().empty());
        }

        TEST(SceneGraphTest, RectClipRestrictsHitTestingToClipRegion) {
            scene::Tree root(nullptr, nullptr);
            scene::Rect* clipped = root.create_rect(100, 100, k_opaque);
            clipped->set_position(20, 30);
            clipped->set_clip(wlr_box{.x = 10, .y = 10, .width = 40, .height = 40});

            EXPECT_EQ(root.node_at(25.0, 35.0, nullptr, nullptr), nullptr);
            EXPECT_EQ(root.node_at(45.0, 55.0, nullptr, nullptr), clipped);
            EXPECT_EQ(root.node_at(75.0, 55.0, nullptr, nullptr), nullptr);
        }

        TEST(SceneGraphTest, RoundedHollowBorderHitTestsRingAndExcludesCornersAndInterior) {
            scene::Tree root(nullptr, nullptr);
            scene::Border* rounded_ring = root.create_border();
            rounded_ring->set_size(100, 100);
            rounded_ring->set_color(k_opaque);
            rounded_ring->set_border(10, 20.0f, 2.0f);

            EXPECT_EQ(root.node_at(2.0, 2.0, nullptr, nullptr), nullptr);
            EXPECT_EQ(root.node_at(50.0, 5.0, nullptr, nullptr), rounded_ring);
            EXPECT_EQ(root.node_at(50.0, 50.0, nullptr, nullptr), nullptr);
        }

        TEST(SceneGraphTest, BufferEffectiveSizeRespectsTransformDestSizeAndReleasesRefOnDestroy) {
            bool destroyed = false;
            scene::Tree root(nullptr, nullptr);
            scene::Buffer* buf = add_dummy_buffer(root, 60, 20, &destroyed);

            EXPECT_EQ(buf->effective_width(), 60);
            EXPECT_EQ(buf->effective_height(), 20);

            buf->set_transform(WL_OUTPUT_TRANSFORM_90);
            EXPECT_EQ(buf->effective_width(), 20);
            EXPECT_EQ(buf->effective_height(), 60);

            buf->set_dest_size(40, 30);
            EXPECT_EQ(buf->effective_width(), 40);
            EXPECT_EQ(buf->effective_height(), 30);

            EXPECT_FALSE(destroyed);
            root.destroy_children();
            EXPECT_TRUE(destroyed);
            EXPECT_TRUE(root.children().empty());
        }

        TEST(SceneGraphTest, BufferHitTestingRespectsNullBufferOpacityAndAcceptsInput) {
            scene::Tree root(nullptr, nullptr);
            root.set_position(10, 20);

            scene::Buffer* empty_buf = root.create_buffer(nullptr);
            empty_buf->set_dest_size(40, 30);
            EXPECT_EQ(root.node_at(20.0, 35.0, nullptr, nullptr), nullptr);
            empty_buf->destroy();

            scene::Buffer* buf = add_dummy_buffer(root, 40, 30);
            buf->set_position(8, 14);

            double sx = 0.0;
            double sy = 0.0;
            EXPECT_EQ(root.node_at(28.0, 44.0, &sx, &sy), buf);
            EXPECT_DOUBLE_EQ(sx, 10.0);
            EXPECT_DOUBLE_EQ(sy, 10.0);

            buf->set_opacity(0.0f);
            EXPECT_EQ(root.node_at(28.0, 44.0, nullptr, nullptr), nullptr);

            buf->set_opacity(1.0f);
            buf->set_accepts_input(false);
            EXPECT_EQ(root.node_at(28.0, 44.0, nullptr, nullptr), nullptr);
        }

        TEST(SceneGraphTest, ForEachBufferVisitsEnabledBuffersWithGlobalCoords) {
            scene::Tree root(nullptr, nullptr);
            root.set_position(10, 20);

            scene::Tree* visible_branch = root.create_tree();
            visible_branch->set_position(5, 10);
            scene::Buffer* visible_buf = add_dummy_buffer(*visible_branch, 40, 30);
            visible_buf->set_position(3, 4);

            scene::Tree* hidden_branch = root.create_tree();
            hidden_branch->set_enabled(false);
            static_cast<void>(add_dummy_buffer(*hidden_branch, 40, 30));

            scene::Buffer* disabled_buf = add_dummy_buffer(*visible_branch, 40, 30);
            disabled_buf->set_enabled(false);

            std::vector<std::tuple<scene::Buffer*, int, int>> visited;
            root.for_each_buffer([&](scene::Buffer* b, int x, int y) { visited.emplace_back(b, x, y); });
            ASSERT_EQ(visited.size(), 1U);
            EXPECT_EQ(std::get<0>(visited[0]), visible_buf);
            EXPECT_EQ(std::get<1>(visited[0]), 18);
            EXPECT_EQ(std::get<2>(visited[0]), 34);
        }

        TEST(SceneGraphTest, BufferCloneIntoCopiesVisualPropertiesAndRejectsInvalidInputs) {
            scene::Tree root(nullptr, nullptr);
            scene::Tree* dst = root.create_tree();

            scene::Buffer* empty_buf = root.create_buffer(nullptr);
            EXPECT_EQ(empty_buf->clone_into(dst), nullptr);

            scene::Buffer* src = add_dummy_buffer(root, 120, 80);
            src->set_source_box({.x = 1.0, .y = 2.0, .width = 60.0, .height = 40.0});
            src->set_dest_size(240, 160);
            src->set_transform(WL_OUTPUT_TRANSFORM_90);
            src->set_filter_mode(WLR_SCALE_FILTER_NEAREST);
            src->set_opacity(0.6f);
            src->set_color_encoding(WLR_COLOR_ENCODING_BT709);
            src->set_color_range(WLR_COLOR_RANGE_FULL);
            src->set_transfer_function(WLR_COLOR_TRANSFER_FUNCTION_SRGB);
            const wlr_color_primaries primaries{
                .red = {.x = 0.64f, .y = 0.33f},
                .green = {.x = 0.30f, .y = 0.60f},
                .blue = {.x = 0.15f, .y = 0.06f},
                .white = {.x = 0.3127f, .y = 0.3290f},
            };
            src->set_primaries(primaries);
            src->set_accepts_input(false);

            EXPECT_EQ(src->clone_into(nullptr), nullptr);

            scene::Buffer* clone = src->clone_into(dst);
            ASSERT_NE(clone, nullptr);
            EXPECT_EQ(clone->parent(), dst);
            EXPECT_EQ(clone->raw_buffer(), src->raw_buffer());
            EXPECT_DOUBLE_EQ(clone->src_box().x, 1.0);
            EXPECT_DOUBLE_EQ(clone->src_box().y, 2.0);
            EXPECT_DOUBLE_EQ(clone->src_box().width, 60.0);
            EXPECT_DOUBLE_EQ(clone->src_box().height, 40.0);
            EXPECT_EQ(clone->effective_width(), 240);
            EXPECT_EQ(clone->effective_height(), 160);
            EXPECT_EQ(clone->transform(), WL_OUTPUT_TRANSFORM_90);
            EXPECT_EQ(clone->filter_mode(), WLR_SCALE_FILTER_NEAREST);
            EXPECT_FLOAT_EQ(clone->opacity(), 0.6f);
            EXPECT_EQ(clone->color_encoding(), WLR_COLOR_ENCODING_BT709);
            EXPECT_EQ(clone->color_range(), WLR_COLOR_RANGE_FULL);
            EXPECT_EQ(clone->transfer_function(), WLR_COLOR_TRANSFER_FUNCTION_SRGB);
            const auto& cloned_primaries = clone->primaries();
            if (!cloned_primaries) {
                FAIL() << "expected cloned primaries to be set";
            }
            EXPECT_FLOAT_EQ(cloned_primaries->red.x, 0.64f);
            EXPECT_FALSE(clone->accepts_input());
        }

        TEST(BorderTest, UpdatePositionsClipsPremultipliesAndRaisesToTop) {
            scene::Tree root(nullptr, nullptr);
            scene::Rect* content = root.create_rect(200, 100, k_opaque);

            Border border;
            border.init(&root);
            ASSERT_EQ(root.children().size(), 2U);
            ASSERT_EQ(root.children().back()->type(), scene::NodeType::Border);
            auto* border_node = static_cast<scene::Border*>(root.children().back());
            EXPECT_FALSE(border_node->enabled());

            content->raise_to_top();
            EXPECT_EQ(root.children().back(), content);

            const std::array<float, 4> color{0.5f, 0.25f, 1.0f, 0.8f};
            const wlr_box clip{.x = 0, .y = 0, .width = 100, .height = 100};
            border.update(200, 100, 4, color, 0.5f, 8.0f, 2.5f, &clip);

            EXPECT_TRUE(border_node->enabled());
            EXPECT_EQ(border_node->x(), -4);
            EXPECT_EQ(border_node->y(), -4);
            EXPECT_EQ(border_node->width(), 208);
            EXPECT_EQ(border_node->height(), 108);
            EXPECT_EQ(border_node->border_width(), 4);
            EXPECT_FLOAT_EQ(border_node->corner_radius(), 8.0f);
            EXPECT_FLOAT_EQ(border_node->corner_power(), 2.5f);
            EXPECT_EQ(root.children().back(), border_node);

            const auto& local_clip = border_node->clip();
            if (!local_clip) {
                FAIL() << "expected border clip to be set";
            }
            EXPECT_EQ(local_clip->x, 4);
            EXPECT_EQ(local_clip->y, 4);
            EXPECT_EQ(local_clip->width, 100);
            EXPECT_EQ(local_clip->height, 100);

            EXPECT_FLOAT_EQ(border_node->color()[0], 0.25f);
            EXPECT_FLOAT_EQ(border_node->color()[1], 0.125f);
            EXPECT_FLOAT_EQ(border_node->color()[2], 0.5f);
            EXPECT_FLOAT_EQ(border_node->color()[3], 0.4f);
        }

        TEST(BorderTest, HideAndInvalidInputsDisableBorder) {
            scene::Tree root(nullptr, nullptr);
            Border border;
            border.init(&root);
            ASSERT_EQ(root.children().size(), 1U);
            ASSERT_EQ(root.children().back()->type(), scene::NodeType::Border);
            auto* border_node = static_cast<scene::Border*>(root.children().back());

            const std::array<float, 4> color{0.5f, 0.25f, 1.0f, 0.8f};

            border.update(200, 100, 4, color, 1.0f, 0.0f, 2.0f, nullptr);
            EXPECT_TRUE(border_node->enabled());
            border.hide();
            EXPECT_FALSE(border_node->enabled());

            border.update(200, 100, 4, color, 1.0f, 0.0f, 2.0f, nullptr);
            EXPECT_TRUE(border_node->enabled());
            const wlr_box disjoint{.x = 500, .y = 500, .width = 10, .height = 10};
            border.update(200, 100, 4, color, 1.0f, 0.0f, 2.0f, &disjoint);
            EXPECT_FALSE(border_node->enabled());

            border.update(200, 100, 4, color, 1.0f, 0.0f, 2.0f, nullptr);
            EXPECT_TRUE(border_node->enabled());
            border.update(200, 100, 0, color, 1.0f, 0.0f, 2.0f, nullptr);
            EXPECT_FALSE(border_node->enabled());

            border.update(200, 100, 4, color, 1.0f, 0.0f, 2.0f, nullptr);
            EXPECT_TRUE(border_node->enabled());
            border.update(200, 100, 4, color, 0.0f, 0.0f, 2.0f, nullptr);
            EXPECT_FALSE(border_node->enabled());
        }

    }

}
