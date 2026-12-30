#include "env.hpp"
#include "frost/render/renderer.hpp"
#include "frost/scene.hpp"
#include "frost/scene/graph.hpp"

#include <drm_fourcc.h>
#include <gtest/gtest.h>
#include <sys/socket.h>
#include <unistd.h>

#include <array>
#include <cstdint>
#include <ctime>
#include <memory>
#include <optional>
#include <tuple>
#include <type_traits>
#include <vector>

extern "C" {
#include <wayland-server-protocol.h>
#include <wlr/backend/headless.h>
}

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

            c->lower_to_bottom();
            EXPECT_EQ(root.children()[0], c);
            EXPECT_EQ(root.children()[1], b);
            EXPECT_EQ(root.children()[2], a);

            c->lower_to_bottom();
            EXPECT_EQ(root.children()[0], c);
            EXPECT_EQ(root.children()[1], b);
            EXPECT_EQ(root.children()[2], a);

            a->place_below(c);
            c->raise_to_top();
            EXPECT_EQ(root.children()[0], a);
            EXPECT_EQ(root.children()[1], b);
            EXPECT_EQ(root.children()[2], c);
            b->lower_to_bottom();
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

        TEST(ShadowTest, UpdatePositionsClipsLowersToBottomAndNeverHits) {
            scene::Tree root(nullptr, nullptr);
            scene::Rect* content = root.create_rect(200, 100, k_opaque);

            Shadow shadow;
            shadow.init(&root);
            ASSERT_EQ(root.children().size(), 2U);
            ASSERT_EQ(root.children().back()->type(), scene::NodeType::Shadow);
            auto* shadow_node = static_cast<scene::Shadow*>(root.children().back());
            EXPECT_FALSE(shadow_node->enabled());
            EXPECT_FALSE(shadow_node->accepts_input());

            const wlr_box clip{.x = -10, .y = 0, .width = 120, .height = 110};
            shadow.update(200, 100, 4, 0.5f, true, 8.0f, 2.5f, &clip, 1.0);

            constexpr int softness = Shadow::default_softness;
            constexpr int off_x = Shadow::default_offset_x;
            constexpr int off_y = Shadow::default_offset_y;

            EXPECT_TRUE(shadow_node->enabled());
            EXPECT_EQ(root.children().front(), shadow_node);
            EXPECT_EQ(root.children().back(), content);
            EXPECT_EQ(shadow_node->x(), -4 - softness + off_x);
            EXPECT_EQ(shadow_node->y(), -4 - softness + off_y);
            EXPECT_EQ(shadow_node->width(), 208 + (softness * 2));
            EXPECT_EQ(shadow_node->height(), 108 + (softness * 2));
            EXPECT_EQ(shadow_node->caster_box().x, softness);
            EXPECT_EQ(shadow_node->caster_box().y, softness);
            EXPECT_EQ(shadow_node->caster_box().width, 208);
            EXPECT_EQ(shadow_node->caster_box().height, 108);
            EXPECT_EQ(shadow_node->cutout_box().x, softness + 4 - off_x);
            EXPECT_EQ(shadow_node->cutout_box().y, softness + 4 - off_y);
            EXPECT_EQ(shadow_node->cutout_box().width, 200);
            EXPECT_EQ(shadow_node->cutout_box().height, 100);
            EXPECT_FLOAT_EQ(shadow_node->softness(), static_cast<float>(softness));
            EXPECT_FLOAT_EQ(shadow_node->caster_radius(), 12.0f);
            EXPECT_FLOAT_EQ(shadow_node->cutout_radius(), 8.0f);
            EXPECT_FLOAT_EQ(shadow_node->corner_power(), 2.5f);
            EXPECT_FLOAT_EQ(shadow_node->color()[3], Shadow::active_alpha * 0.5f);

            const auto& local_clip = shadow_node->clip();
            if (!local_clip) {
                FAIL() << "expected shadow clip to be set";
            }
            EXPECT_EQ(local_clip->x, -10 - shadow_node->x());
            EXPECT_EQ(local_clip->y, -shadow_node->y());
            EXPECT_EQ(local_clip->width, 120);
            EXPECT_EQ(local_clip->height, 110);

            EXPECT_EQ(root.node_at(-5.0, 50.0, nullptr, nullptr), nullptr);
            EXPECT_EQ(root.node_at(50.0, 50.0, nullptr, nullptr), content);

            shadow.update(200, 100, 0, 1.0f, false, 10.0f, 2.0f, nullptr, 0.5);
            EXPECT_TRUE(shadow_node->enabled());
            EXPECT_FLOAT_EQ(shadow_node->color()[3], Shadow::inactive_alpha);
            EXPECT_FLOAT_EQ(shadow_node->softness(), static_cast<float>(softness) * 0.5f);
            EXPECT_FLOAT_EQ(shadow_node->caster_radius(), 10.0f);
            EXPECT_FLOAT_EQ(shadow_node->cutout_radius(), 10.0f);
            EXPECT_FALSE(shadow_node->clip().has_value());

            const wlr_box enclosing_clip{.x = -100, .y = -100, .width = 500, .height = 400};
            shadow.update(200, 100, 0, 1.0f, false, 10.0f, 2.0f, &enclosing_clip, 0.5);
            EXPECT_TRUE(shadow_node->enabled());
            EXPECT_FALSE(shadow_node->clip().has_value());
        }

        TEST(ShadowTest, HideAndInvalidInputsDisableShadow) {
            scene::Tree root(nullptr, nullptr);
            Shadow shadow;
            shadow.init(&root);
            ASSERT_EQ(root.children().size(), 1U);
            ASSERT_EQ(root.children().back()->type(), scene::NodeType::Shadow);
            auto* shadow_node = static_cast<scene::Shadow*>(root.children().back());

            shadow.update(200, 100, 2, 1.0f, true);
            EXPECT_TRUE(shadow_node->enabled());
            shadow.hide();
            EXPECT_FALSE(shadow_node->enabled());

            shadow.update(200, 100, 2, 1.0f, true);
            EXPECT_TRUE(shadow_node->enabled());
            const wlr_box disjoint{.x = 500, .y = 500, .width = 10, .height = 10};
            shadow.update(200, 100, 2, 1.0f, true, 0.0f, 2.0f, &disjoint);
            EXPECT_FALSE(shadow_node->enabled());

            shadow.update(200, 100, 2, 1.0f, true);
            EXPECT_TRUE(shadow_node->enabled());
            shadow.update(0, 100, 2, 1.0f, true);
            EXPECT_FALSE(shadow_node->enabled());

            shadow.update(200, 100, 2, 1.0f, true);
            EXPECT_TRUE(shadow_node->enabled());
            shadow.update(200, 100, 2, 0.0f, true);
            EXPECT_FALSE(shadow_node->enabled());

            shadow.update(200, 100, 2, 1.0f, true);
            EXPECT_TRUE(shadow_node->enabled());
            shadow.update(200, 100, 2, 1.0f, true, 0.0f, 2.0f, nullptr, 0.0);
            EXPECT_FALSE(shadow_node->enabled());
        }

        struct TestShmBuffer {
            wlr_buffer base{};
            uint32_t format = DRM_FORMAT_ARGB8888;
            size_t stride = 0;
            std::vector<uint8_t>* pixels = nullptr;
        };
        static_assert(std::is_standard_layout_v<TestShmBuffer>);

        void test_shm_buffer_destroy(wlr_buffer* wlr_buf) {
            auto* buf = reinterpret_cast<TestShmBuffer*>(wlr_buf);
            wlr_buffer_finish(&buf->base);
            delete buf->pixels;
            delete buf;
        }

        bool test_shm_buffer_begin_data_ptr_access(wlr_buffer* wlr_buf, uint32_t /*flags*/, void** data,
                                                   uint32_t* format, size_t* stride) {
            auto* buf = reinterpret_cast<TestShmBuffer*>(wlr_buf);
            *data = buf->pixels->data();
            *format = buf->format;
            *stride = buf->stride;
            return true;
        }

        void test_shm_buffer_end_data_ptr_access(wlr_buffer* /*wlr_buf*/) {}

        constexpr wlr_buffer_impl k_test_shm_buffer_impl{
            .destroy = test_shm_buffer_destroy,
            .get_dmabuf = nullptr,
            .get_shm = nullptr,
            .begin_data_ptr_access = test_shm_buffer_begin_data_ptr_access,
            .end_data_ptr_access = test_shm_buffer_end_data_ptr_access,
        };

        scene::Buffer* add_shm_buffer(scene::Tree& parent, int width, int height, uint8_t alpha = 255) {
            const size_t stride = static_cast<size_t>(width) * 4U;
            auto pixels = std::make_unique<std::vector<uint8_t>>(stride * static_cast<size_t>(height), alpha);
            auto* raw = new TestShmBuffer{};
            raw->stride = stride;
            raw->pixels = pixels.release();
            wlr_buffer_init(&raw->base, &k_test_shm_buffer_impl, width, height);
            scene::Buffer* buf = parent.create_buffer(&raw->base);
            wlr_buffer_drop(&raw->base);
            return buf;
        }

        struct OutputStateGuard {
            wlr_output_state state{};

            OutputStateGuard() noexcept { wlr_output_state_init(&state); }
            OutputStateGuard(const OutputStateGuard&) = delete;
            OutputStateGuard& operator=(const OutputStateGuard&) = delete;
            ~OutputStateGuard() { wlr_output_state_finish(&state); }
        };

        struct TestSurface {
            wlr_surface surface{};
            wl_client* client = nullptr;
            bool initialized = false;

            TestSurface() = default;
            TestSurface(const TestSurface&) = delete;
            TestSurface& operator=(const TestSurface&) = delete;

            void init(wl_client* wl_client_ptr, int width, int height, bool opaque) {
                client = wl_client_ptr;
                surface.resource = wl_resource_create(client, &wl_surface_interface, 6, 0);
                surface.current.width = width;
                surface.current.height = height;
                surface.mapped = true;
                wl_list_init(&surface.current.frame_callback_list);
                wl_list_init(&surface.current_outputs);
                wl_list_init(&surface.WLR_PRIVATE.synced);
                wlr_addon_set_init(&surface.addons);
                if (opaque) {
                    pixman_region32_init_rect(&surface.opaque_region, 0, 0, static_cast<unsigned>(width),
                                              static_cast<unsigned>(height));
                } else {
                    pixman_region32_init(&surface.opaque_region);
                }
                initialized = true;
            }

            void queue_frame_callback() {
                wl_resource* cb = wl_resource_create(client, &wl_callback_interface, 1, 0);
                ASSERT_NE(cb, nullptr);
                wl_resource_set_destructor(cb, [](wl_resource* res) { wl_list_remove(wl_resource_get_link(res)); });
                wl_list_insert(&surface.current.frame_callback_list, wl_resource_get_link(cb));
            }

            [[nodiscard]] bool frame_done_fired() const noexcept {
                return wl_list_empty(&surface.current.frame_callback_list) != 0;
            }

            ~TestSurface() {
                if (!initialized) {
                    return;
                }
                wl_resource* res = nullptr;
                wl_resource* tmp = nullptr;
                wl_resource_for_each_safe(res, tmp, &surface.current.frame_callback_list) {
                    wl_resource_destroy(res);
                }
                wlr_addon_set_finish(&surface.addons);
                pixman_region32_fini(&surface.opaque_region);
                if (surface.resource) {
                    wl_resource_destroy(surface.resource);
                }
            }
        };

        struct HeadlessSceneEnv {
            test::ScopedEnv force_sw{"WLR_RENDERER_FORCE_SOFTWARE", "1"};
            wl_display* display = nullptr;
            wlr_backend* backend = nullptr;
            wlr_renderer* renderer = nullptr;
            wlr_allocator* allocator = nullptr;
            wlr_output* output = nullptr;
            wlr_output_layout* output_layout = nullptr;
            wl_client* client = nullptr;
            int peer_fd = -1;
            std::unique_ptr<Scene> scene;
            std::unique_ptr<scene::SceneOutput> scene_output;

            HeadlessSceneEnv() = default;
            HeadlessSceneEnv(const HeadlessSceneEnv&) = delete;
            HeadlessSceneEnv& operator=(const HeadlessSceneEnv&) = delete;

            [[nodiscard]] bool init(unsigned int width, unsigned int height) {
                display = wl_display_create();
                if (!display) {
                    return false;
                }
                backend = wlr_headless_backend_create(wl_display_get_event_loop(display));
                if (!backend) {
                    return false;
                }
                renderer = render::Renderer::create(backend);
                if (!renderer) {
                    return false;
                }
                allocator = wlr_allocator_autocreate(backend, renderer);
                if (!allocator) {
                    return false;
                }
                if (!wlr_backend_start(backend)) {
                    return false;
                }
                output = wlr_headless_add_output(backend, width, height);
                if (!output || !wlr_output_init_render(output, allocator, renderer)) {
                    return false;
                }

                wlr_output_state enable_state{};
                wlr_output_state_init(&enable_state);
                wlr_output_state_set_enabled(&enable_state, true);
                const bool enabled = wlr_output_commit_state(output, &enable_state);
                wlr_output_state_finish(&enable_state);
                if (!enabled) {
                    return false;
                }

                output_layout = wlr_output_layout_create(display);
                if (!output_layout) {
                    return false;
                }
                wlr_output_layout_output* lo = wlr_output_layout_add_auto(output_layout, output);
                if (!lo) {
                    return false;
                }

                std::array<int, 2> sv{-1, -1};
                if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sv.data()) != 0) {
                    return false;
                }
                peer_fd = sv[1];
                client = wl_client_create(display, sv[0]);
                if (!client) {
                    close(sv[0]);
                    return false;
                }

                scene = std::make_unique<Scene>(display, output_layout);
                scene_output = scene->create_output(output);
                if (!scene_output) {
                    return false;
                }
                scene->add_to_output_layout(lo, scene_output.get());
                return true;
            }

            void teardown_scene() {
                scene_output.reset();
                scene.reset();
            }

            ~HeadlessSceneEnv() {
                teardown_scene();
                if (client) {
                    wl_client_destroy(client);
                }
                if (peer_fd >= 0) {
                    close(peer_fd);
                }
                if (output_layout) {
                    wlr_output_layout_destroy(output_layout);
                }
                if (backend) {
                    wlr_backend_destroy(backend);
                }
                if (allocator) {
                    wlr_allocator_destroy(allocator);
                }
                if (renderer) {
                    wlr_renderer_destroy(renderer);
                }
                if (display) {
                    wl_display_destroy(display);
                }
            }
        };

        TEST(SceneGraphTest, GenerationBumpsOnSceneMutations) {
            struct DisplayDeleter {
                void operator()(wl_display* d) const noexcept { wl_display_destroy(d); }
            };
            struct LayoutDeleter {
                void operator()(wlr_output_layout* l) const noexcept { wlr_output_layout_destroy(l); }
            };

            const std::unique_ptr<wl_display, DisplayDeleter> display(wl_display_create());
            ASSERT_NE(display, nullptr);
            const std::unique_ptr<wlr_output_layout, LayoutDeleter> layout(wlr_output_layout_create(display.get()));
            ASSERT_NE(layout, nullptr);

            Scene scene(display.get(), layout.get());
            uint64_t gen = scene.generation();

            scene::Rect* rect = scene.windows()->create_rect(20, 20, k_opaque);
            EXPECT_GT(scene.generation(), gen);
            gen = scene.generation();

            rect->set_position(10, 15);
            EXPECT_GT(scene.generation(), gen);
            gen = scene.generation();

            rect->set_position(10, 15);
            EXPECT_EQ(scene.generation(), gen);

            rect->set_size(40, 30);
            EXPECT_GT(scene.generation(), gen);
            gen = scene.generation();

            rect->set_enabled(false);
            EXPECT_GT(scene.generation(), gen);
            gen = scene.generation();

            scene::Buffer* buf = add_dummy_buffer(*scene.windows(), 32, 32);
            EXPECT_GT(scene.generation(), gen);
            gen = scene.generation();

            buf->set_opacity(0.5f);
            EXPECT_GT(scene.generation(), gen);
            gen = scene.generation();

            buf->set_opacity(0.5f);
            EXPECT_EQ(scene.generation(), gen);

            buf->destroy();
            EXPECT_GT(scene.generation(), gen);
        }

        TEST(SceneGraphTest, SurfaceAttachmentDestroyCleansUpChildSubsurfaceTrees) {
            auto init_surface = [](wlr_surface& surf) {
                wl_signal_init(&surf.events.commit);
                wl_signal_init(&surf.events.map);
                wl_signal_init(&surf.events.unmap);
                wl_signal_init(&surf.events.new_subsurface);
                wl_signal_init(&surf.events.destroy);
                wl_list_init(&surf.current.subsurfaces_below);
                wl_list_init(&surf.current.subsurfaces_above);
                wl_list_init(&surf.current.frame_callback_list);
                wl_list_init(&surf.current_outputs);
                wl_list_init(&surf.WLR_PRIVATE.synced);
                wlr_addon_set_init(&surf.addons);
            };

            wlr_surface parent_surf{};
            wlr_surface child_surf{};
            init_surface(parent_surf);
            init_surface(child_surf);

            wlr_subsurface child_sub{};
            child_sub.surface = &child_surf;
            child_sub.parent = &parent_surf;
            wl_signal_init(&child_sub.events.destroy);
            wl_list_insert(&parent_surf.current.subsurfaces_above, &child_sub.current.link);

            scene::Tree root(nullptr, nullptr);
            scene::Tree* parent_tree = scene::create_subsurface_tree(&root, &parent_surf);
            ASSERT_NE(parent_tree, nullptr);
            ASSERT_EQ(parent_tree->children().size(), 2U);

            scene::Tree* child_tree = nullptr;
            scene::Buffer* parent_buf = nullptr;
            for (scene::Node* child : parent_tree->children()) {
                if (child->type() == scene::NodeType::Tree) {
                    child_tree = static_cast<scene::Tree*>(child);
                } else if (child->type() == scene::NodeType::Buffer) {
                    parent_buf = static_cast<scene::Buffer*>(child);
                }
            }
            ASSERT_NE(child_tree, nullptr);
            ASSERT_NE(parent_buf, nullptr);

            bool child_tree_destroyed = false;
            WlListener child_destroy;
            child_destroy.connect_once(child_tree->destroy_signal(),
                                       [&child_tree_destroyed](void*) { child_tree_destroyed = true; });

            wl_signal_emit_mutable(&parent_surf.events.destroy, &parent_surf);
            EXPECT_TRUE(child_tree_destroyed);
            ASSERT_EQ(parent_tree->children().size(), 1U);
            EXPECT_EQ(parent_tree->children()[0], parent_buf);
            EXPECT_FALSE(parent_buf->enabled());

            wl_signal_emit_mutable(&child_sub.events.destroy, &child_sub);
            wl_signal_emit_mutable(&child_surf.events.destroy, &child_surf);

            wlr_addon_set_finish(&child_surf.addons);
            wlr_addon_set_finish(&parent_surf.addons);
        }

        TEST(SceneOutputTest, SinglePassFrameDoneCacheHandlesOcclusionZeroOpacityAndInvalidation) {
            HeadlessSceneEnv env;
            ASSERT_TRUE(env.init(64, 64));

            TestSurface bottom_surf;
            TestSurface zero_below_surf;
            TestSurface mid_surf;
            TestSurface zero_above_surf;
            bottom_surf.init(env.client, 64, 64, true);
            zero_below_surf.init(env.client, 16, 16, false);
            mid_surf.init(env.client, 64, 64, true);
            zero_above_surf.init(env.client, 16, 16, false);

            struct SceneTeardownGuard {
                HeadlessSceneEnv& env;
                explicit SceneTeardownGuard(HeadlessSceneEnv& e) noexcept : env(e) {}
                SceneTeardownGuard(const SceneTeardownGuard&) = delete;
                SceneTeardownGuard& operator=(const SceneTeardownGuard&) = delete;
                ~SceneTeardownGuard() { env.teardown_scene(); }
            };
            const SceneTeardownGuard teardown_guard(env);

            scene::Buffer* bottom_buf = add_shm_buffer(*env.scene->windows(), 64, 64);
            bottom_buf->set_surface(&bottom_surf.surface);

            scene::Buffer* zero_below_buf = add_shm_buffer(*env.scene->windows(), 16, 16);
            zero_below_buf->set_position(8, 8);
            zero_below_buf->set_opacity(0.0f);
            zero_below_buf->set_surface(&zero_below_surf.surface);

            scene::Buffer* mid_buf = add_shm_buffer(*env.scene->windows(), 64, 64);
            mid_buf->set_surface(&mid_surf.surface);

            scene::Buffer* zero_above_buf = add_shm_buffer(*env.scene->windows(), 16, 16);
            zero_above_buf->set_position(8, 8);
            zero_above_buf->set_opacity(0.0f);
            zero_above_buf->set_surface(&zero_above_surf.surface);

            auto queue_all = [&] {
                bottom_surf.queue_frame_callback();
                zero_below_surf.queue_frame_callback();
                mid_surf.queue_frame_callback();
                zero_above_surf.queue_frame_callback();
            };

            const timespec ts{.tv_sec = 1, .tv_nsec = 0};

            queue_all();
            {
                OutputStateGuard guard;
                ASSERT_TRUE(env.scene_output->build_state(&guard.state));
                EXPECT_NE(guard.state.committed & WLR_OUTPUT_STATE_BUFFER, 0U);
                EXPECT_EQ(guard.state.buffer, mid_buf->raw_buffer());
                EXPECT_EQ(guard.state.committed & WLR_OUTPUT_STATE_SIGNAL_TIMELINE, 0U);
                ASSERT_TRUE(wlr_output_commit_state(env.output, &guard.state));
            }

            env.scene_output->send_frame_done(&ts);
            EXPECT_FALSE(bottom_surf.frame_done_fired());
            EXPECT_FALSE(zero_below_surf.frame_done_fired());
            EXPECT_TRUE(mid_surf.frame_done_fired());
            EXPECT_TRUE(zero_above_surf.frame_done_fired());

            constexpr std::array<float, 4> translucent{0.0f, 0.0f, 0.0f, 0.25f};
            scene::Rect* overlay = env.scene->ui()->create_rect(4, 4, translucent);
            ASSERT_NE(overlay, nullptr);

            queue_all();
            {
                OutputStateGuard guard;
                ASSERT_TRUE(env.scene_output->build_state(&guard.state));
                EXPECT_NE(guard.state.committed & WLR_OUTPUT_STATE_BUFFER, 0U);
                EXPECT_NE(guard.state.buffer, mid_buf->raw_buffer());
                EXPECT_EQ(guard.state.committed & WLR_OUTPUT_STATE_SIGNAL_TIMELINE, 0U);
                ASSERT_TRUE(wlr_output_commit_state(env.output, &guard.state));
            }

            env.scene_output->send_frame_done(&ts);
            EXPECT_FALSE(bottom_surf.frame_done_fired());
            EXPECT_FALSE(zero_below_surf.frame_done_fired());
            EXPECT_TRUE(mid_surf.frame_done_fired());
            EXPECT_TRUE(zero_above_surf.frame_done_fired());

            queue_all();
            env.scene_output->send_frame_done(&ts);
            EXPECT_FALSE(bottom_surf.frame_done_fired());
            EXPECT_FALSE(zero_below_surf.frame_done_fired());
            EXPECT_TRUE(mid_surf.frame_done_fired());
            EXPECT_TRUE(zero_above_surf.frame_done_fired());

            queue_all();
            env.scene_output->damage_whole();
            {
                OutputStateGuard guard;
                ASSERT_TRUE(env.scene_output->build_state(&guard.state));
            }

            mid_buf->set_enabled(false);
            env.scene_output->send_frame_done(&ts);
            EXPECT_TRUE(bottom_surf.frame_done_fired());
            EXPECT_TRUE(zero_below_surf.frame_done_fired());
            EXPECT_FALSE(mid_surf.frame_done_fired());
            EXPECT_TRUE(zero_above_surf.frame_done_fired());
        }

        TEST(SceneGraphTest, EmptyClipBlocksHitTestingAndIntersectsEmpty) {
            scene::Tree root(nullptr, nullptr);
            scene::Tree* branch = root.create_tree();
            scene::Rect* rect = branch->create_rect(100, 100, k_opaque);
            ASSERT_NE(rect, nullptr);

            EXPECT_EQ(root.node_at(50.0, 50.0, nullptr, nullptr), rect);

            branch->set_clip(wlr_box{});
            EXPECT_EQ(root.node_at(50.0, 50.0, nullptr, nullptr), nullptr);

            std::optional<wlr_box> out;
            EXPECT_FALSE(scene::intersect_clip_box(std::nullopt, wlr_box{}, 10, 20, out));
        }

        TEST(SceneOutputTest, RendersShadowNodeAndTracksHollowDamage) {
            HeadlessSceneEnv env;
            ASSERT_TRUE(env.init(64, 64));

            scene::Rect* bg = env.scene->windows()->create_rect(64, 64, k_opaque);
            ASSERT_NE(bg, nullptr);

            scene::Tree* win = env.scene->windows()->create_tree();
            win->set_position(20, 20);
            Shadow shadow;
            shadow.init(win);
            shadow.update(24, 24, 0, 1.0f, true, 4.0f, 2.0f, nullptr, 0.5);
            scene::Rect* body = win->create_rect(24, 24, {0.2f, 0.4f, 0.8f, 1.0f});
            ASSERT_NE(body, nullptr);
            ASSERT_EQ(win->children().front()->type(), scene::NodeType::Shadow);
            auto* shadow_node = static_cast<scene::Shadow*>(win->children().front());

            {
                OutputStateGuard guard;
                ASSERT_TRUE(env.scene_output->build_state(&guard.state));
                EXPECT_NE(guard.state.committed & WLR_OUTPUT_STATE_BUFFER, 0U);
                ASSERT_TRUE(wlr_output_commit_state(env.output, &guard.state));
            }

            const uint64_t gen_before = env.scene->generation();
            shadow.update(24, 24, 0, 0.8f, false, 4.0f, 2.0f, nullptr, 0.5);
            EXPECT_EQ(env.scene->generation(), gen_before);
            EXPECT_TRUE(env.scene_output->needs_frame());
            {
                OutputStateGuard guard;
                ASSERT_TRUE(env.scene_output->build_state(&guard.state));
                EXPECT_NE(guard.state.committed & WLR_OUTPUT_STATE_BUFFER, 0U);
                ASSERT_TRUE(wlr_output_commit_state(env.output, &guard.state));
            }

            scene::Shadow::Config zero_alpha_cfg{
                .x = shadow_node->x(),
                .y = shadow_node->y(),
                .width = shadow_node->width(),
                .height = shadow_node->height(),
                .caster_box = shadow_node->caster_box(),
                .caster_radius = shadow_node->caster_radius(),
                .cutout_box = shadow_node->cutout_box(),
                .cutout_radius = shadow_node->cutout_radius(),
                .corner_power = shadow_node->corner_power(),
                .softness = shadow_node->softness(),
                .color = {0.0f, 0.0f, 0.0f, 0.0f},
                .clip = shadow_node->clip(),
            };
            shadow_node->configure(zero_alpha_cfg);
            EXPECT_EQ(env.scene->generation(), gen_before);
            EXPECT_TRUE(env.scene_output->needs_frame());
            {
                OutputStateGuard guard;
                ASSERT_TRUE(env.scene_output->build_state(&guard.state));
                EXPECT_NE(guard.state.committed & WLR_OUTPUT_STATE_BUFFER, 0U);
                ASSERT_TRUE(wlr_output_commit_state(env.output, &guard.state));
            }

            scene::Shadow::Config degenerate_cfg = zero_alpha_cfg;
            degenerate_cfg.caster_box = {.x = 0, .y = 0, .width = 0, .height = 0};
            degenerate_cfg.color = {0.0f, 0.0f, 0.0f, 0.5f};
            shadow_node->configure(degenerate_cfg);
            EXPECT_FALSE(env.scene_output->needs_frame());

            shadow.update(24, 24, 0, 1.0f, true, 4.0f, 2.0f, nullptr, 0.5);
            EXPECT_TRUE(env.scene_output->needs_frame());
            {
                OutputStateGuard guard;
                ASSERT_TRUE(env.scene_output->build_state(&guard.state));
                EXPECT_NE(guard.state.committed & WLR_OUTPUT_STATE_BUFFER, 0U);
                ASSERT_TRUE(wlr_output_commit_state(env.output, &guard.state));
            }

            shadow.hide();
            EXPECT_TRUE(env.scene_output->needs_frame());
            {
                OutputStateGuard guard;
                ASSERT_TRUE(env.scene_output->build_state(&guard.state));
                EXPECT_NE(guard.state.committed & WLR_OUTPUT_STATE_BUFFER, 0U);
                ASSERT_TRUE(wlr_output_commit_state(env.output, &guard.state));
            }
        }

    }

}
