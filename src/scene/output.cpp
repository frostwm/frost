#include "frost/render/pass.hpp"
#include "frost/scene/graph.hpp"
#include "frost/scene.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

namespace frost::scene {

    namespace {

        struct RenderItem {
            bool is_rect = false;
            bool is_border = false;
            const Rect* rect = nullptr;
            Buffer* buffer = nullptr;
            wlr_texture* texture = nullptr;
            wlr_box dst_box{};
            wlr_box inner_box{};
            float outer_radius = 0.0f;
            float inner_radius = 0.0f;
            float corner_power = 2.0f;
            wlr_fbox src_box{};
            std::optional<wlr_box> clip_phys;
            std::optional<render::RoundClip> round_clip;
            bool clipped = false;
            bool has_opaque = false;
            bool fully_opaque = false;
            pixman_region32_t opaque_phys{};
            pixman_region32_t visible_damage{};

            RenderItem() noexcept {
                pixman_region32_init(&opaque_phys);
                pixman_region32_init(&visible_damage);
            }
            ~RenderItem() {
                pixman_region32_fini(&opaque_phys);
                pixman_region32_fini(&visible_damage);
            }
            RenderItem(const RenderItem&) = delete;
            RenderItem& operator=(const RenderItem&) = delete;
            RenderItem(RenderItem&& other) noexcept
                : is_rect(other.is_rect), is_border(other.is_border), rect(other.rect), buffer(other.buffer),
                  texture(other.texture), dst_box(other.dst_box), inner_box(other.inner_box),
                  outer_radius(other.outer_radius), inner_radius(other.inner_radius), corner_power(other.corner_power),
                  src_box(other.src_box), clip_phys(other.clip_phys), round_clip(other.round_clip),
                  clipped(other.clipped), has_opaque(other.has_opaque), fully_opaque(other.fully_opaque) {
                pixman_region32_init(&opaque_phys);
                pixman_region32_init(&visible_damage);
                pixman_region32_copy(&opaque_phys, &other.opaque_phys);
                pixman_region32_copy(&visible_damage, &other.visible_damage);
            }
        };

        [[nodiscard]] wlr_box scale_box_outward(const wlr_box& box, float scale) noexcept {
            const int x1 = static_cast<int>(std::floor(static_cast<double>(box.x) * scale));
            const int y1 = static_cast<int>(std::floor(static_cast<double>(box.y) * scale));
            const int x2 = static_cast<int>(std::ceil(static_cast<double>(box.x + box.width) * scale));
            const int y2 = static_cast<int>(std::ceil(static_cast<double>(box.y + box.height) * scale));
            return {.x = x1, .y = y1, .width = std::max(0, x2 - x1), .height = std::max(0, y2 - y1)};
        }

        void scale_region_inward(pixman_region32_t* dst, const pixman_region32_t* src, float scale) noexcept {
            pixman_region32_clear(dst);
            int nrects = 0;
            const pixman_box32_t* rects = pixman_region32_rectangles(const_cast<pixman_region32_t*>(src), &nrects);
            for (int i = 0; i < nrects; ++i) {
                const int x1 = static_cast<int>(std::ceil(static_cast<double>(rects[i].x1) * scale));
                const int y1 = static_cast<int>(std::ceil(static_cast<double>(rects[i].y1) * scale));
                const int x2 = static_cast<int>(std::floor(static_cast<double>(rects[i].x2) * scale));
                const int y2 = static_cast<int>(std::floor(static_cast<double>(rects[i].y2) * scale));
                if (x2 > x1 && y2 > y1) {
                    pixman_region32_union_rect(dst, dst, x1, y1, static_cast<unsigned>(x2 - x1),
                                               static_cast<unsigned>(y2 - y1));
                }
            }
        }

        [[nodiscard]] wlr_box logical_to_phys_box(const wlr_box& out_local, float scale, wl_output_transform transform,
                                                  int eff_px_w, int eff_px_h) noexcept {
            const wlr_box scaled = scale_box_outward(out_local, scale);
            wlr_box phys{};
            wlr_box_transform(&phys, &scaled, wlr_output_transform_invert(transform), eff_px_w, eff_px_h);
            return phys;
        }

        [[nodiscard]] bool region_covers_box(const pixman_region32_t* region, const wlr_box& box) noexcept {
            if (box.width <= 0 || box.height <= 0) {
                return false;
            }
            pixman_region32_t rem;
            pixman_region32_init_rect(&rem, box.x, box.y, static_cast<unsigned>(box.width),
                                      static_cast<unsigned>(box.height));
            pixman_region32_subtract(&rem, &rem, const_cast<pixman_region32_t*>(region));
            const bool covered = !pixman_region32_not_empty(&rem);
            pixman_region32_fini(&rem);
            return covered;
        }

        void subtract_rounded_corners(pixman_region32_t* region, const wlr_box& box, float radius) noexcept {
            if (radius <= 0.0f || box.width <= 0 || box.height <= 0) {
                return;
            }
            const int r = std::min({static_cast<int>(std::ceil(radius)) + 1, box.width, box.height});
            if (r <= 0) {
                return;
            }
            const auto ur = static_cast<unsigned>(r);
            pixman_region32_t corners;
            pixman_region32_init(&corners);
            pixman_region32_union_rect(&corners, &corners, box.x, box.y, ur, ur);
            pixman_region32_union_rect(&corners, &corners, box.x + box.width - r, box.y, ur, ur);
            pixman_region32_union_rect(&corners, &corners, box.x, box.y + box.height - r, ur, ur);
            pixman_region32_union_rect(&corners, &corners, box.x + box.width - r, box.y + box.height - r, ur, ur);
            pixman_region32_subtract(region, region, &corners);
            pixman_region32_fini(&corners);
        }

        [[nodiscard]] wlr_box round_clip_bounds(const RoundClip& rc) noexcept {
            wlr_box bounds = rc.box;
            if (rc.border_overlap) {
                bounds.x -= 1;
                bounds.y -= 1;
                bounds.width += 2;
                bounds.height += 2;
            }
            return bounds;
        }

        [[nodiscard]] render::RoundClip make_render_round_clip(const RoundClip& rc, const wlr_box& out_box, float scale,
                                                               wl_output_transform transform, int eff_px_w,
                                                               int eff_px_h) noexcept {
            const wlr_box rc_local{
                .x = rc.box.x - out_box.x,
                .y = rc.box.y - out_box.y,
                .width = rc.box.width,
                .height = rc.box.height,
            };
            return {
                .box = logical_to_phys_box(rc_local, scale, transform, eff_px_w, eff_px_h),
                .radius = rc.radius * scale,
                .power = rc.power,
                .expand = rc.border_overlap ? 0.5f : 0.0f,
            };
        }

        void clip_opaque_to_round_clip(pixman_region32_t* opaque, const render::RoundClip& rc) noexcept {
            pixman_region32_t rc_reg;
            pixman_region32_init_rect(&rc_reg, rc.box.x, rc.box.y, static_cast<unsigned>(std::max(0, rc.box.width)),
                                      static_cast<unsigned>(std::max(0, rc.box.height)));
            pixman_region32_intersect(opaque, opaque, &rc_reg);
            pixman_region32_fini(&rc_reg);
            subtract_rounded_corners(opaque, rc.box, rc.radius + rc.expand);
        }

        void notify_leaves_for_disabled(const Tree* tree, wlr_output* wlr_out) noexcept;

        void collect_items(const Tree* tree, int origin_x, int origin_y, const std::optional<wlr_box>& clip_box,
                           const std::optional<RoundClip>& round_clip, const wlr_box& out_box, wlr_output* wlr_out,
                           int eff_px_w, int eff_px_h, std::vector<RenderItem>& out_items) {
            std::optional<wlr_box> eff_clip = clip_box;
            if (tree->clip() && !intersect_clip_box(eff_clip, *tree->clip(), origin_x, origin_y, eff_clip)) {
                notify_leaves_for_disabled(tree, wlr_out);
                return;
            }

            std::optional<RoundClip> eff_round = round_clip;
            if (tree->round_clip() && tree->round_clip()->radius > 0.0f) {
                RoundClip rc = *tree->round_clip();
                rc.box.x += origin_x;
                rc.box.y += origin_y;
                eff_round = rc;
            }

            const float scale = wlr_out->scale;
            const wl_output_transform transform = wlr_out->transform;

            for (Node* child : tree->children()) {
                if (!child->enabled()) {
                    if (child->type() == NodeType::Tree) {
                        notify_leaves_for_disabled(static_cast<const Tree*>(child), wlr_out);
                    } else if (child->type() == NodeType::Buffer) {
                        static_cast<Buffer*>(child)->sync_output_enter(wlr_out, false);
                    }
                    continue;
                }
                const int cx = origin_x + child->x();
                const int cy = origin_y + child->y();

                if (child->type() == NodeType::Tree) {
                    collect_items(static_cast<const Tree*>(child), cx, cy, eff_clip, eff_round, out_box, wlr_out,
                                  eff_px_w, eff_px_h, out_items);
                } else if (child->type() == NodeType::Rect) {
                    const auto* r = static_cast<const Rect*>(child);
                    if (r->width() <= 0 || r->height() <= 0 || r->color()[3] <= 0.0f) {
                        continue;
                    }
                    const wlr_box full_lbox{.x = cx, .y = cy, .width = r->width(), .height = r->height()};
                    wlr_box lbox = full_lbox;
                    if (eff_clip && !wlr_box_intersection(&lbox, &lbox, &*eff_clip)) {
                        continue;
                    }
                    if (r->clip()) {
                        wlr_box rclip = *r->clip();
                        rclip.x += cx;
                        rclip.y += cy;
                        if (!wlr_box_intersection(&lbox, &lbox, &rclip)) {
                            continue;
                        }
                    }
                    wlr_box vis{};
                    if (!wlr_box_intersection(&vis, &lbox, &out_box)) {
                        continue;
                    }

                    if (const int bw = r->border_width(); bw > 0) {
                        const wlr_box full_local{
                            .x = full_lbox.x - out_box.x,
                            .y = full_lbox.y - out_box.y,
                            .width = full_lbox.width,
                            .height = full_lbox.height,
                        };
                        const wlr_box inner_local{
                            .x = full_local.x + bw,
                            .y = full_local.y + bw,
                            .width = std::max(0, full_local.width - (2 * bw)),
                            .height = std::max(0, full_local.height - (2 * bw)),
                        };
                        RenderItem item;
                        item.is_rect = true;
                        item.is_border = true;
                        item.rect = r;
                        item.dst_box = logical_to_phys_box(full_local, scale, transform, eff_px_w, eff_px_h);
                        if (inner_local.width > 0 && inner_local.height > 0) {
                            item.inner_box = logical_to_phys_box(inner_local, scale, transform, eff_px_w, eff_px_h);
                        }
                        const float in_r = r->corner_radius();
                        item.inner_radius = in_r * scale;
                        item.outer_radius = (in_r > 0.0f) ? ((in_r + static_cast<float>(bw)) * scale) : 0.0f;
                        item.corner_power = r->corner_power();
                        if (!wlr_box_equal(&vis, &full_lbox)) {
                            const wlr_box vis_local{
                                .x = vis.x - out_box.x,
                                .y = vis.y - out_box.y,
                                .width = vis.width,
                                .height = vis.height,
                            };
                            item.clip_phys = logical_to_phys_box(vis_local, scale, transform, eff_px_w, eff_px_h);
                            item.clipped = true;
                        }
                        out_items.push_back(std::move(item));
                        continue;
                    }

                    if (eff_round && eff_round->radius > 0.0f) {
                        const wlr_box rbounds = round_clip_bounds(*eff_round);
                        if (!wlr_box_intersection(&vis, &vis, &rbounds)) {
                            continue;
                        }
                    }

                    const wlr_box local{
                        .x = vis.x - out_box.x,
                        .y = vis.y - out_box.y,
                        .width = vis.width,
                        .height = vis.height,
                    };
                    RenderItem item;
                    item.is_rect = true;
                    item.rect = r;
                    item.dst_box = logical_to_phys_box(local, scale, transform, eff_px_w, eff_px_h);
                    item.has_opaque = r->color()[3] >= 1.0f;
                    item.fully_opaque = item.has_opaque;
                    if (item.has_opaque && item.dst_box.width > 0 && item.dst_box.height > 0) {
                        pixman_region32_union_rect(&item.opaque_phys, &item.opaque_phys, item.dst_box.x, item.dst_box.y,
                                                   static_cast<unsigned>(item.dst_box.width),
                                                   static_cast<unsigned>(item.dst_box.height));
                    }
                    if (eff_round && eff_round->radius > 0.0f) {
                        item.round_clip =
                            make_render_round_clip(*eff_round, out_box, scale, transform, eff_px_w, eff_px_h);
                        if (item.has_opaque) {
                            clip_opaque_to_round_clip(&item.opaque_phys, *item.round_clip);
                            item.has_opaque = pixman_region32_not_empty(&item.opaque_phys);
                            item.fully_opaque = false;
                        }
                    }
                    out_items.push_back(std::move(item));
                } else if (child->type() == NodeType::Buffer) {
                    auto* b = static_cast<Buffer*>(child);
                    const int bw = b->effective_width();
                    const int bh = b->effective_height();
                    if (!b->raw_buffer() || bw <= 0 || bh <= 0) {
                        b->sync_output_enter(wlr_out, false);
                        continue;
                    }

                    const wlr_box full_lbox{.x = cx, .y = cy, .width = bw, .height = bh};
                    wlr_box clipped_lbox = full_lbox;
                    bool clipped = false;
                    if (eff_clip) {
                        if (!wlr_box_intersection(&clipped_lbox, &full_lbox, &*eff_clip)) {
                            b->sync_output_enter(wlr_out, false);
                            continue;
                        }
                        clipped = !wlr_box_equal(&clipped_lbox, &full_lbox);
                    }
                    if (eff_round && eff_round->radius > 0.0f) {
                        const wlr_box rbounds = round_clip_bounds(*eff_round);
                        if (!wlr_box_intersection(&clipped_lbox, &clipped_lbox, &rbounds)) {
                            b->sync_output_enter(wlr_out, false);
                            continue;
                        }
                        clipped = clipped || !wlr_box_equal(&clipped_lbox, &full_lbox);
                    }

                    wlr_box vis{};
                    if (!wlr_box_intersection(&vis, &clipped_lbox, &out_box)) {
                        b->sync_output_enter(wlr_out, false);
                        continue;
                    }

                    b->sync_output_enter(wlr_out, true, vis.width * vis.height);
                    if (b->opacity() <= 0.0f) {
                        continue;
                    }

                    const wlr_box full_local{
                        .x = full_lbox.x - out_box.x,
                        .y = full_lbox.y - out_box.y,
                        .width = full_lbox.width,
                        .height = full_lbox.height,
                    };
                    RenderItem item;
                    item.is_rect = false;
                    item.buffer = b;
                    item.dst_box = logical_to_phys_box(full_local, scale, transform, eff_px_w, eff_px_h);
                    item.src_box = b->src_box();
                    item.clipped = clipped;

                    if (clipped) {
                        const wlr_box vis_local{
                            .x = vis.x - out_box.x,
                            .y = vis.y - out_box.y,
                            .width = vis.width,
                            .height = vis.height,
                        };
                        item.clip_phys = logical_to_phys_box(vis_local, scale, transform, eff_px_w, eff_px_h);
                    }

                    if (eff_round && eff_round->radius > 0.0f) {
                        item.round_clip =
                            make_render_round_clip(*eff_round, out_box, scale, transform, eff_px_w, eff_px_h);
                    }

                    if (b->opacity() >= 1.0f && b->surface()) {
                        const wlr_surface* s = b->surface();
                        if (pixman_region32_not_empty(const_cast<pixman_region32_t*>(&s->opaque_region)) &&
                            s->current.width == bw && s->current.height == bh) {
                            pixman_region32_t op;
                            pixman_region32_init(&op);
                            pixman_region32_copy(&op, const_cast<pixman_region32_t*>(&s->opaque_region));
                            pixman_region32_translate(&op, full_local.x, full_local.y);
                            if (clipped) {
                                pixman_region32_t c_reg;
                                pixman_region32_init_rect(&c_reg, vis.x - out_box.x, vis.y - out_box.y,
                                                          static_cast<unsigned>(vis.width),
                                                          static_cast<unsigned>(vis.height));
                                pixman_region32_intersect(&op, &op, &c_reg);
                                pixman_region32_fini(&c_reg);
                            }
                            pixman_region32_t op_scaled;
                            pixman_region32_init(&op_scaled);
                            scale_region_inward(&op_scaled, &op, scale);
                            wlr_region_transform(&item.opaque_phys, &op_scaled, wlr_output_transform_invert(transform),
                                                 eff_px_w, eff_px_h);
                            pixman_region32_fini(&op_scaled);
                            pixman_region32_fini(&op);
                            if (item.round_clip) {
                                clip_opaque_to_round_clip(&item.opaque_phys, *item.round_clip);
                            }
                            item.has_opaque = pixman_region32_not_empty(&item.opaque_phys);
                            item.fully_opaque = !item.round_clip && item.has_opaque &&
                                                region_covers_box(&item.opaque_phys, item.dst_box);
                        }
                    }

                    out_items.push_back(std::move(item));
                }
            }
        }

        void notify_leaves_for_disabled(const Tree* tree, wlr_output* wlr_out) noexcept {
            for (Node* child : tree->children()) {
                if (child->type() == NodeType::Buffer) {
                    static_cast<Buffer*>(child)->sync_output_enter(wlr_out, false);
                } else if (child->type() == NodeType::Tree) {
                    notify_leaves_for_disabled(static_cast<const Tree*>(child), wlr_out);
                }
            }
        }

        struct FrameDoneEntry {
            const Buffer* buffer = nullptr;
            wlr_box vis{};
            bool opaque_rect = false;
            wlr_box opaque_box{};
            std::optional<RoundClip> round_clip;
        };

        void collect_frame_done_entries(const Tree* tree, int origin_x, int origin_y,
                                        const std::optional<wlr_box>& clip_box,
                                        const std::optional<RoundClip>& round_clip, const wlr_box& out_box,
                                        std::vector<FrameDoneEntry>& out) {
            std::optional<wlr_box> eff_clip = clip_box;
            if (tree->clip() && !intersect_clip_box(eff_clip, *tree->clip(), origin_x, origin_y, eff_clip)) {
                return;
            }
            std::optional<RoundClip> eff_round = round_clip;
            if (tree->round_clip() && tree->round_clip()->radius > 0.0f) {
                RoundClip rc = *tree->round_clip();
                rc.box.x += origin_x;
                rc.box.y += origin_y;
                eff_round = rc;
            }

            for (Node* child : tree->children()) {
                if (!child->enabled()) {
                    continue;
                }
                const int cx = origin_x + child->x();
                const int cy = origin_y + child->y();
                if (child->type() == NodeType::Tree) {
                    collect_frame_done_entries(static_cast<const Tree*>(child), cx, cy, eff_clip, eff_round, out_box,
                                               out);
                } else if (child->type() == NodeType::Rect) {
                    const auto* r = static_cast<const Rect*>(child);
                    if (r->width() <= 0 || r->height() <= 0 || r->color()[3] < 1.0f || r->border_width() > 0) {
                        continue;
                    }
                    wlr_box lbox{.x = cx, .y = cy, .width = r->width(), .height = r->height()};
                    if (eff_clip && !wlr_box_intersection(&lbox, &lbox, &*eff_clip)) {
                        continue;
                    }
                    if (r->clip()) {
                        wlr_box rclip = *r->clip();
                        rclip.x += cx;
                        rclip.y += cy;
                        if (!wlr_box_intersection(&lbox, &lbox, &rclip)) {
                            continue;
                        }
                    }
                    if (eff_round && eff_round->radius > 0.0f && !wlr_box_intersection(&lbox, &lbox, &eff_round->box)) {
                        continue;
                    }
                    wlr_box vis{};
                    if (wlr_box_intersection(&vis, &lbox, &out_box)) {
                        out.push_back({
                            .buffer = nullptr,
                            .vis = vis,
                            .opaque_rect = true,
                            .opaque_box = vis,
                            .round_clip = eff_round,
                        });
                    }
                } else if (child->type() == NodeType::Buffer) {
                    const auto* b = static_cast<const Buffer*>(child);
                    const int bw = b->effective_width();
                    const int bh = b->effective_height();
                    if (!b->raw_buffer() || bw <= 0 || bh <= 0) {
                        continue;
                    }
                    wlr_box lbox{.x = cx, .y = cy, .width = bw, .height = bh};
                    if (eff_clip && !wlr_box_intersection(&lbox, &lbox, &*eff_clip)) {
                        continue;
                    }
                    if (eff_round && eff_round->radius > 0.0f && !wlr_box_intersection(&lbox, &lbox, &eff_round->box)) {
                        continue;
                    }
                    wlr_box vis{};
                    if (wlr_box_intersection(&vis, &lbox, &out_box)) {
                        out.push_back(
                            {.buffer = b, .vis = vis, .opaque_rect = false, .opaque_box = {}, .round_clip = eff_round});
                    }
                }
            }
        }

        [[nodiscard]] bool is_default_scanout_color(const Buffer* b) noexcept {
            const auto tf = b->transfer_function();
            if (tf != static_cast<wlr_color_transfer_function>(0) && tf != WLR_COLOR_TRANSFER_FUNCTION_GAMMA22 &&
                tf != WLR_COLOR_TRANSFER_FUNCTION_SRGB) {
                return false;
            }
            if (b->primaries().has_value()) {
                return false;
            }
            if (b->color_encoding() != WLR_COLOR_ENCODING_NONE || b->color_range() != WLR_COLOR_RANGE_NONE) {
                return false;
            }
            return true;
        }

    }

    void SceneOutput::handle_output_destroy(wl_listener* listener, void* /*data*/) {
        auto* hook = wl_container_of(listener, static_cast<SignalHook*>(nullptr), listener);
        hook->unlink();
        if (auto* self = static_cast<SceneOutput*>(hook->owner)) {
            self->on_output_destroy();
        }
    }

    void SceneOutput::handle_layout_destroy(wl_listener* listener, void* /*data*/) {
        auto* hook = wl_container_of(listener, static_cast<SignalHook*>(nullptr), listener);
        hook->unlink();
        if (auto* self = static_cast<SceneOutput*>(hook->owner)) {
            self->m_layout_output = nullptr;
        }
    }

    void SceneOutput::handle_feedback_surface_destroy(wl_listener* listener, void* /*data*/) {
        auto* hook = wl_container_of(listener, static_cast<SignalHook*>(nullptr), listener);
        hook->unlink();
        if (auto* self = static_cast<SceneOutput*>(hook->owner)) {
            self->m_scanout_feedback_surface = nullptr;
            self->m_scanout_feedback_debounce = 0;
        }
    }

    SceneOutput::SceneOutput(Scene& scene, wlr_output* output) : m_scene(scene), m_output(output) {
        wlr_damage_ring_init(&m_damage_ring);
        m_listeners.listen(&output->events.commit, this, &SceneOutput::on_output_commit);
        m_listeners.listen(&output->events.damage, this, &SceneOutput::on_output_damage);
        m_listeners.listen(&output->events.needs_frame, this, &SceneOutput::on_output_needs_frame);
        m_output_destroy_hook.owner = this;
        m_output_destroy_hook.listener.notify = &SceneOutput::handle_output_destroy;
        wl_signal_add(&output->events.destroy, &m_output_destroy_hook.listener);

        if (output->backend && output->backend->features.timeline && output->renderer &&
            output->renderer->features.timeline) {
            int drm_fd = wlr_backend_get_drm_fd(output->backend);
            if (drm_fd < 0) {
                drm_fd = wlr_renderer_get_drm_fd(output->renderer);
            }
            if (drm_fd >= 0) {
                m_in_timeline = wlr_drm_syncobj_timeline_create(drm_fd);
                m_out_timeline = wlr_drm_syncobj_timeline_create(drm_fd);
                if (!m_in_timeline || !m_out_timeline) {
                    wlr_drm_syncobj_timeline_unref(m_in_timeline);
                    wlr_drm_syncobj_timeline_unref(m_out_timeline);
                    m_in_timeline = nullptr;
                    m_out_timeline = nullptr;
                }
            }
        }
    }

    SceneOutput::~SceneOutput() {
        note_scanout_candidate(nullptr);
        clear_sw_gamma_transform();
        destroy_timelines();
        m_feedback_destroy_hook.unlink();
        m_layout_destroy_hook.unlink();
        m_output_destroy_hook.unlink();
        m_listeners.clear();
        if (m_output && m_scene.root()) {
            notify_leaves_for_disabled(m_scene.root(), m_output);
        }
        wlr_damage_ring_finish(&m_damage_ring);
        m_scene.unregister_output(this);
    }

    void SceneOutput::clear_sw_gamma_transform() noexcept {
        if (m_sw_gamma_transform) {
            wlr_color_transform_unref(m_sw_gamma_transform);
            m_sw_gamma_transform = nullptr;
        }
    }

    void SceneOutput::destroy_timelines() noexcept {
        if (m_out_timeline && m_pending_out_point != 0) {
            wlr_drm_syncobj_timeline_signal(m_out_timeline, m_pending_out_point);
            m_pending_out_point = 0;
        }
        wlr_drm_syncobj_timeline_unref(m_in_timeline);
        wlr_drm_syncobj_timeline_unref(m_out_timeline);
        m_in_timeline = nullptr;
        m_out_timeline = nullptr;
    }

    void SceneOutput::note_scanout_candidate(wlr_surface* surface) noexcept {
        if (!surface) {
            m_scanout_feedback_debounce = 0;
            update_scanout_feedback(nullptr);
            return;
        }
        if (m_scanout_feedback_surface && m_scanout_feedback_surface != surface) {
            update_scanout_feedback(nullptr);
            m_scanout_feedback_debounce = 0;
        }
        constexpr uint8_t k_debounce_frames = 30;
        if (m_scanout_feedback_debounce < k_debounce_frames) {
            ++m_scanout_feedback_debounce;
        }
        if (m_scanout_feedback_debounce >= k_debounce_frames) {
            update_scanout_feedback(surface);
        }
    }

    void SceneOutput::update_scanout_feedback(wlr_surface* surface) noexcept {
        if (m_scanout_feedback_surface == surface) {
            return;
        }
        wlr_linux_dmabuf_v1* dmabuf = m_scene.linux_dmabuf();
        if (m_scanout_feedback_surface && dmabuf) {
            wlr_linux_dmabuf_v1_set_surface_feedback(dmabuf, m_scanout_feedback_surface, nullptr);
        }
        m_feedback_destroy_hook.unlink();
        m_scanout_feedback_surface = nullptr;

        if (!surface || !dmabuf || !m_output || !m_output->renderer || !m_output->backend ||
            wlr_backend_get_drm_fd(m_output->backend) < 0) {
            return;
        }

        const wlr_linux_dmabuf_feedback_v1_init_options opts{
            .main_renderer = m_output->renderer,
            .scanout_primary_output = m_output,
            .output_layer_feedback_event = nullptr,
        };
        wlr_linux_dmabuf_feedback_v1 feedback{};
        if (wlr_linux_dmabuf_feedback_v1_init_with_options(&feedback, &opts)) {
            if (wlr_linux_dmabuf_v1_set_surface_feedback(dmabuf, surface, &feedback)) {
                m_scanout_feedback_surface = surface;
                m_feedback_destroy_hook.owner = this;
                m_feedback_destroy_hook.listener.notify = &SceneOutput::handle_feedback_surface_destroy;
                wl_signal_add(&surface->events.destroy, &m_feedback_destroy_hook.listener);
            }
            wlr_linux_dmabuf_feedback_v1_finish(&feedback);
        }
    }

    void SceneOutput::set_layout_output(wlr_output_layout_output* layout_output) noexcept {
        m_layout_destroy_hook.unlink();
        m_layout_output = layout_output;
        if (m_layout_output) {
            set_position(m_layout_output->x, m_layout_output->y);
            m_layout_destroy_hook.owner = this;
            m_layout_destroy_hook.listener.notify = &SceneOutput::handle_layout_destroy;
            wl_signal_add(&m_layout_output->events.destroy, &m_layout_destroy_hook.listener);
        }
    }

    void SceneOutput::set_position(int x, int y) noexcept {
        if (m_x != x || m_y != y) {
            m_x = x;
            m_y = y;
            damage_whole();
        }
    }

    void SceneOutput::damage_whole() noexcept {
        m_force_damage = true;
        wlr_damage_ring_add_whole(&m_damage_ring);
        if (m_output && m_output->enabled) {
            wlr_output_schedule_frame(m_output);
        }
    }

    void SceneOutput::damage_layout_box(const wlr_box& box) noexcept {
        if (!m_output || !m_output->enabled || box.width <= 0 || box.height <= 0) {
            return;
        }
        if (m_layout_output) {
            m_x = m_layout_output->x;
            m_y = m_layout_output->y;
        }

        int eff_w = 0;
        int eff_h = 0;
        wlr_output_effective_resolution(m_output, &eff_w, &eff_h);
        if (eff_w <= 0 || eff_h <= 0) {
            return;
        }

        const wlr_box out_box{.x = m_x, .y = m_y, .width = eff_w, .height = eff_h};
        wlr_box vis{};
        if (!wlr_box_intersection(&vis, &box, &out_box)) {
            return;
        }

        int eff_px_w = 0;
        int eff_px_h = 0;
        wlr_output_transformed_resolution(m_output, &eff_px_w, &eff_px_h);
        const wlr_box local{.x = vis.x - m_x, .y = vis.y - m_y, .width = vis.width, .height = vis.height};
        wlr_box phys = logical_to_phys_box(local, m_output->scale, m_output->transform, eff_px_w, eff_px_h);

        if (m_output->scale != std::floor(m_output->scale)) {
            const int x1 = std::max(0, phys.x - 1);
            const int y1 = std::max(0, phys.y - 1);
            const int x2 = std::min(m_output->width, phys.x + phys.width + 1);
            const int y2 = std::min(m_output->height, phys.y + phys.height + 1);
            phys = {.x = x1, .y = y1, .width = std::max(0, x2 - x1), .height = std::max(0, y2 - y1)};
        }

        if (phys.width > 0 && phys.height > 0) {
            wlr_damage_ring_add_box(&m_damage_ring, &phys);
            wlr_output_schedule_frame(m_output);
        }
    }

    void SceneOutput::set_gamma_control(wlr_gamma_control_v1* control) noexcept {
        m_gamma_control = control;
        m_gamma_dirty = true;
        clear_sw_gamma_transform();
        damage_whole();
    }

    bool SceneOutput::needs_frame() const noexcept {
        if (!m_output || !m_output->enabled) {
            return false;
        }
        return m_force_damage || m_gamma_dirty || m_output->needs_frame ||
               pixman_region32_not_empty(const_cast<pixman_region32_t*>(&m_damage_ring.current));
    }

    void SceneOutput::on_output_commit(const wlr_output_event_commit* event) {
        if (!event || !event->state) {
            return;
        }
        m_pending_gamma_commit = false;
        m_pending_out_point = 0;

        if ((event->state->committed & WLR_OUTPUT_STATE_ENABLED) != 0 && !event->state->enabled) {
            if (m_output && m_scene.root()) {
                notify_leaves_for_disabled(m_scene.root(), m_output);
            }
            note_scanout_candidate(nullptr);
            m_prev_scanout = false;
            return;
        }

        constexpr uint32_t full_damage_mask =
            WLR_OUTPUT_STATE_MODE | WLR_OUTPUT_STATE_TRANSFORM | WLR_OUTPUT_STATE_SCALE | WLR_OUTPUT_STATE_ENABLED |
            WLR_OUTPUT_STATE_COLOR_TRANSFORM | WLR_OUTPUT_STATE_IMAGE_DESCRIPTION | WLR_OUTPUT_STATE_RENDER_FORMAT;
        if ((event->state->committed & full_damage_mask) != 0) {
            damage_whole();
        }
    }

    void SceneOutput::on_output_damage(const wlr_output_event_damage* event) {
        if (!event || !event->damage || !m_output || !m_output->enabled) {
            return;
        }
        int eff_px_w = 0;
        int eff_px_h = 0;
        wlr_output_transformed_resolution(m_output, &eff_px_w, &eff_px_h);
        pixman_region32_t damage;
        pixman_region32_init(&damage);
        wlr_region_transform(&damage, const_cast<pixman_region32_t*>(event->damage),
                             wlr_output_transform_invert(m_output->transform), eff_px_w, eff_px_h);
        wlr_damage_ring_add(&m_damage_ring, &damage);
        pixman_region32_fini(&damage);
        wlr_output_schedule_frame(m_output);
    }

    void SceneOutput::on_output_needs_frame() {
        if (m_output && m_output->enabled) {
            wlr_output_schedule_frame(m_output);
        }
    }

    void SceneOutput::on_output_destroy() {
        m_listeners.clear();
        note_scanout_candidate(nullptr);
        clear_sw_gamma_transform();
        destroy_timelines();
        if (m_output && m_scene.root()) {
            notify_leaves_for_disabled(m_scene.root(), m_output);
        }
        m_output = nullptr;
        m_gamma_control = nullptr;
        m_gamma_dirty = false;
        m_pending_gamma_commit = false;
    }

    void SceneOutput::on_commit_failed() noexcept {
        if (m_out_timeline && m_pending_out_point != 0) {
            wlr_drm_syncobj_timeline_signal(m_out_timeline, m_pending_out_point);
            m_pending_out_point = 0;
        }
        if (m_pending_gamma_commit) {
            if (m_gamma_control) {
                wlr_gamma_control_v1_send_failed_and_destroy(m_gamma_control);
                m_gamma_control = nullptr;
            } else {
                m_gamma_dirty = true;
            }
        }
        m_pending_gamma_commit = false;
        damage_whole();
    }

    bool SceneOutput::build_state(wlr_output_state* state) {
        if (!m_output || !m_output->enabled || !m_output->renderer || !state) {
            return false;
        }
        if (m_layout_output) {
            m_x = m_layout_output->x;
            m_y = m_layout_output->y;
        }

        int eff_w = 0;
        int eff_h = 0;
        wlr_output_effective_resolution(m_output, &eff_w, &eff_h);
        if (eff_w <= 0 || eff_h <= 0) {
            return false;
        }

        const int phys_w = m_output->width;
        const int phys_h = m_output->height;
        int eff_px_w = 0;
        int eff_px_h = 0;
        wlr_output_transformed_resolution(m_output, &eff_px_w, &eff_px_h);
        const wlr_box out_box{.x = m_x, .y = m_y, .width = eff_w, .height = eff_h};

        const size_t hw_gamma_size = wlr_output_get_gamma_size(m_output);
        bool gamma_applied_this_build = false;
        if (m_gamma_dirty) {
            m_gamma_dirty = false;
            clear_sw_gamma_transform();
            if (m_gamma_control) {
                if (hw_gamma_size > 0) {
                    if (!wlr_gamma_control_v1_apply(m_gamma_control, state)) {
                        wlr_gamma_control_v1_send_failed_and_destroy(m_gamma_control);
                        m_gamma_control = nullptr;
                    } else {
                        m_pending_gamma_commit = true;
                        gamma_applied_this_build = true;
                    }
                } else {
                    m_sw_gamma_transform = wlr_gamma_control_v1_get_color_transform(m_gamma_control);
                    if (!m_sw_gamma_transform) {
                        wlr_gamma_control_v1_send_failed_and_destroy(m_gamma_control);
                        m_gamma_control = nullptr;
                    }
                }
            } else if (hw_gamma_size > 0) {
                wlr_gamma_control_v1_apply(nullptr, state);
                m_pending_gamma_commit = true;
                gamma_applied_this_build = true;
            }
        }
        auto rollback_gamma = [&] noexcept {
            if (gamma_applied_this_build) {
                m_gamma_dirty = true;
                m_pending_gamma_commit = false;
            }
        };

        std::vector<RenderItem> items;
        if (m_scene.root()) {
            collect_items(m_scene.root(), 0, 0, std::nullopt, std::nullopt, out_box, m_output, eff_px_w, eff_px_h,
                          items);
        }

        wlr_surface* scanout_candidate_surface = nullptr;
        constexpr uint32_t scanout_blocked_mask =
            WLR_OUTPUT_STATE_MODE | WLR_OUTPUT_STATE_ENABLED | WLR_OUTPUT_STATE_RENDER_FORMAT;
        if ((state->committed & scanout_blocked_mask) == 0 && !m_sw_gamma_transform && !m_output->image_description &&
            wlr_output_is_direct_scanout_allowed(m_output) && !items.empty() && !items.back().is_rect &&
            items.back().buffer) {
            auto& top = items.back();
            wlr_buffer* scan_buf = top.buffer->raw_buffer();
            if (auto* client_buf = scan_buf ? wlr_client_buffer_get(scan_buf) : nullptr;
                client_buf && client_buf->source && client_buf->source->n_locks > 0) {
                scan_buf = client_buf->source;
            }
            const bool covers_full =
                top.dst_box.x == 0 && top.dst_box.y == 0 && top.dst_box.width == phys_w && top.dst_box.height == phys_h;
            if (scan_buf && covers_full && !top.clipped && top.fully_opaque && top.buffer->opacity() >= 1.0f &&
                top.buffer->transform() == m_output->transform && scan_buf->width == phys_w &&
                scan_buf->height == phys_h && is_default_scanout_color(top.buffer)) {
                const bool full_src =
                    wlr_fbox_empty(&top.src_box) || (top.src_box.x == 0.0 && top.src_box.y == 0.0 &&
                                                     top.src_box.width == static_cast<double>(scan_buf->width) &&
                                                     top.src_box.height == static_cast<double>(scan_buf->height));
                if (full_src) {
                    bool sync_ok = true;
                    wlr_drm_syncobj_timeline* wait_timeline = nullptr;
                    uint64_t wait_point = 0;
                    if (wlr_surface* surf = top.buffer->surface()) {
                        scanout_candidate_surface = surf;
                        if (auto* sync_state = wlr_linux_drm_syncobj_v1_get_surface_state(surf);
                            sync_state && sync_state->acquire_timeline) {
                            if (m_output->backend && m_output->backend->features.timeline) {
                                wait_timeline = sync_state->acquire_timeline;
                                wait_point = sync_state->acquire_point;
                            } else {
                                sync_ok = false;
                            }
                        }
                    }

                    if (sync_ok) {
                        wlr_output_state pending;
                        wlr_output_state_init(&pending);
                        if (wlr_output_state_copy(&pending, state)) {
                            if (wait_timeline) {
                                wlr_output_state_set_wait_timeline(&pending, wait_timeline, wait_point);
                            }
                            bool set_signal_timeline = false;
                            uint64_t next_out_point = 0;
                            if (m_out_timeline) {
                                next_out_point = m_out_point + 1;
                                wlr_output_state_set_signal_timeline(&pending, m_out_timeline, next_out_point);
                                set_signal_timeline = true;
                            }
                            wlr_output_state_set_buffer(&pending, scan_buf);
                            if (wlr_output_test_state(m_output, &pending) && wlr_output_state_copy(state, &pending)) {
                                wlr_output_state_finish(&pending);
                                if (set_signal_timeline) {
                                    m_out_point = next_out_point;
                                    m_pending_out_point = m_out_point;
                                }
                                note_scanout_candidate(scanout_candidate_surface);
                                if (wlr_surface* surf = top.buffer->surface()) {
                                    wlr_presentation_surface_scanned_out_on_output(surf, m_output);
                                    if (set_signal_timeline) {
                                        if (auto* sync_state = wlr_linux_drm_syncobj_v1_get_surface_state(surf)) {
                                            wlr_linux_drm_syncobj_v1_state_add_release_point(
                                                sync_state, m_out_timeline, m_out_point, m_output->event_loop);
                                        }
                                    }
                                }
                                m_prev_scanout = true;
                                m_force_damage = false;
                                pixman_region32_clear(&m_damage_ring.current);
                                return true;
                            }
                        }
                        wlr_output_state_finish(&pending);
                    }
                }
            }
        }

        note_scanout_candidate(scanout_candidate_surface);

        if (m_prev_scanout) {
            m_prev_scanout = false;
            m_force_damage = true;
            wlr_damage_ring_add_whole(&m_damage_ring);
        }

        if (!wlr_output_configure_primary_swapchain(m_output, state, &m_output->swapchain)) {
            rollback_gamma();
            damage_whole();
            return false;
        }

        wlr_buffer* buffer = wlr_swapchain_acquire(m_output->swapchain);
        if (!buffer) {
            rollback_gamma();
            damage_whole();
            return false;
        }

        pixman_region32_t commit_damage;
        pixman_region32_init(&commit_damage);
        pixman_region32_copy(&commit_damage, &m_damage_ring.current);

        pixman_region32_t frame_damage;
        pixman_region32_init(&frame_damage);
        wlr_damage_ring_rotate_buffer(&m_damage_ring, buffer, &frame_damage);

        if (m_force_damage) {
            m_force_damage = false;
            pixman_region32_union_rect(&frame_damage, &frame_damage, 0, 0, static_cast<unsigned>(buffer->width),
                                       static_cast<unsigned>(buffer->height));
            pixman_region32_union_rect(&commit_damage, &commit_damage, 0, 0, static_cast<unsigned>(buffer->width),
                                       static_cast<unsigned>(buffer->height));
        }

        pixman_region32_t buf_bounds;
        pixman_region32_init_rect(&buf_bounds, 0, 0, static_cast<unsigned>(buffer->width),
                                  static_cast<unsigned>(buffer->height));
        pixman_region32_intersect(&frame_damage, &frame_damage, &buf_bounds);
        pixman_region32_intersect(&commit_damage, &commit_damage, &buf_bounds);

        for (auto& item : items) {
            if (!item.is_rect && item.buffer) {
                item.texture = item.buffer->acquire_texture(m_output->renderer);
                if (!item.texture) {
                    item.has_opaque = false;
                    item.fully_opaque = false;
                }
            }
        }

        pixman_region32_t remaining;
        pixman_region32_init(&remaining);
        pixman_region32_copy(&remaining, &frame_damage);

        for (auto it = items.rbegin(); it != items.rend(); ++it) {
            if (!pixman_region32_not_empty(&remaining)) {
                break;
            }
            if (!it->is_rect && !it->texture) {
                continue;
            }
            const wlr_box& clip_box = it->clip_phys ? *it->clip_phys : it->dst_box;
            if (clip_box.width <= 0 || clip_box.height <= 0) {
                continue;
            }
            pixman_region32_t item_bounds;
            pixman_region32_init_rect(&item_bounds, clip_box.x, clip_box.y, static_cast<unsigned>(clip_box.width),
                                      static_cast<unsigned>(clip_box.height));
            if (it->is_border && it->inner_box.width > 2 && it->inner_box.height > 2) {
                pixman_region32_t hollow;
                pixman_region32_init_rect(&hollow, it->inner_box.x + 1, it->inner_box.y + 1,
                                          static_cast<unsigned>(it->inner_box.width - 2),
                                          static_cast<unsigned>(it->inner_box.height - 2));
                if (it->inner_radius > 0.0f) {
                    subtract_rounded_corners(&hollow, it->inner_box, it->inner_radius);
                }
                pixman_region32_subtract(&item_bounds, &item_bounds, &hollow);
                pixman_region32_fini(&hollow);
            }
            pixman_region32_intersect(&it->visible_damage, &remaining, &item_bounds);
            pixman_region32_fini(&item_bounds);

            if (it->has_opaque && pixman_region32_not_empty(&it->opaque_phys)) {
                pixman_region32_subtract(&remaining, &remaining, &it->opaque_phys);
            }
        }

        wlr_buffer_pass_options pass_opts{};
        pass_opts.color_transform = m_sw_gamma_transform;
        const bool use_explicit_sync = (m_in_timeline != nullptr && m_out_timeline != nullptr);
        const uint64_t next_in_point = use_explicit_sync ? (m_in_point + 1) : 0;
        if (use_explicit_sync) {
            pass_opts.signal_timeline = m_in_timeline;
            pass_opts.signal_point = next_in_point;
        }

        wlr_render_pass* pass = wlr_renderer_begin_buffer_pass(m_output->renderer, buffer, &pass_opts);
        if (!pass) {
            pixman_region32_fini(&remaining);
            pixman_region32_fini(&buf_bounds);
            pixman_region32_fini(&frame_damage);
            pixman_region32_fini(&commit_damage);
            wlr_buffer_unlock(buffer);
            rollback_gamma();
            damage_whole();
            return false;
        }

        if (pixman_region32_not_empty(&remaining)) {
            wlr_render_rect_options bg{};
            bg.box = {.x = 0, .y = 0, .width = buffer->width, .height = buffer->height};
            bg.color = {.r = 0.0f, .g = 0.0f, .b = 0.0f, .a = 1.0f};
            bg.clip = &remaining;
            bg.blend_mode = WLR_RENDER_BLEND_MODE_NONE;
            wlr_render_pass_add_rect(pass, &bg);
        }

        auto* frost_pass = render::Pass::from_wlr(pass);
        for (auto& item : items) {
            if (!pixman_region32_not_empty(&item.visible_damage)) {
                continue;
            }
            if (item.is_border && item.rect) {
                const auto& c = item.rect->color();
                if (frost_pass) {
                    const render::BorderOptions bopts{
                        .outer_box = item.dst_box,
                        .inner_box = item.inner_box,
                        .color = {.r = c[0], .g = c[1], .b = c[2], .a = c[3]},
                        .clip = &item.visible_damage,
                        .outer_radius = item.outer_radius,
                        .inner_radius = item.inner_radius,
                        .power = item.corner_power,
                    };
                    frost_pass->add_border(bopts);
                }
            } else if (item.is_rect && item.rect) {
                const auto& c = item.rect->color();
                wlr_render_rect_options ropts{};
                ropts.box = item.dst_box;
                ropts.color = {.r = c[0], .g = c[1], .b = c[2], .a = c[3]};
                ropts.clip = &item.visible_damage;
                ropts.blend_mode = (c[3] >= 1.0f && !item.round_clip) ? WLR_RENDER_BLEND_MODE_NONE
                                                                      : WLR_RENDER_BLEND_MODE_PREMULTIPLIED;
                if (frost_pass && item.round_clip) {
                    frost_pass->add_rect(ropts, &*item.round_clip);
                } else {
                    wlr_render_pass_add_rect(pass, &ropts);
                }
            } else if (item.buffer && item.texture) {
                wlr_texture* tex = item.texture;
                const float alpha = item.buffer->opacity();
                const auto& primaries = item.buffer->primaries();
                wlr_render_texture_options topts{
                    .texture = tex,
                    .src_box = item.src_box,
                    .dst_box = item.dst_box,
                    .alpha = &alpha,
                    .clip = &item.visible_damage,
                    .transform = wlr_output_transform_compose(wlr_output_transform_invert(item.buffer->transform()),
                                                              m_output->transform),
                    .filter_mode = item.buffer->filter_mode(),
                    .blend_mode = WLR_RENDER_BLEND_MODE_PREMULTIPLIED,
                    .transfer_function = item.buffer->transfer_function(),
                    .primaries = primaries ? &*primaries : nullptr,
                    .color_encoding = item.buffer->color_encoding(),
                    .color_range = item.buffer->color_range(),
                    .luminance_multiplier = nullptr,
                    .wait_timeline = nullptr,
                    .wait_point = 0,
                };

                if (wlr_surface* surf = item.buffer->surface()) {
                    if (auto* sync_state = wlr_linux_drm_syncobj_v1_get_surface_state(surf)) {
                        topts.wait_timeline = sync_state->acquire_timeline;
                        topts.wait_point = sync_state->acquire_point;
                    }
                    wlr_presentation_surface_textured_on_output(surf, m_output);
                }

                const render::RoundClip* rc = item.round_clip ? &*item.round_clip : nullptr;
                auto draw_tex = [&](const render::RoundClip* round_clip) {
                    if (frost_pass && round_clip) {
                        frost_pass->add_texture(topts, round_clip);
                    } else {
                        wlr_render_pass_add_texture(pass, &topts);
                    }
                };

                if (item.has_opaque && pixman_region32_not_empty(&item.opaque_phys)) {
                    pixman_region32_t opaque_part;
                    pixman_region32_t translucent_part;
                    pixman_region32_init(&opaque_part);
                    pixman_region32_init(&translucent_part);
                    pixman_region32_intersect(&opaque_part, &item.visible_damage, &item.opaque_phys);
                    pixman_region32_subtract(&translucent_part, &item.visible_damage, &item.opaque_phys);

                    if (pixman_region32_not_empty(&opaque_part)) {
                        topts.clip = &opaque_part;
                        topts.blend_mode = WLR_RENDER_BLEND_MODE_NONE;
                        draw_tex(nullptr);
                        topts.wait_timeline = nullptr;
                        topts.wait_point = 0;
                    }
                    if (pixman_region32_not_empty(&translucent_part)) {
                        topts.clip = &translucent_part;
                        topts.blend_mode = WLR_RENDER_BLEND_MODE_PREMULTIPLIED;
                        draw_tex(rc);
                    }
                    pixman_region32_fini(&opaque_part);
                    pixman_region32_fini(&translucent_part);
                } else {
                    draw_tex(rc);
                }
            }
        }

        wlr_output_add_software_cursors_to_render_pass(m_output, pass, &frame_damage);

        const bool submitted = wlr_render_pass_submit(pass);
        if (submitted) {
            wlr_output_state_set_buffer(state, buffer);
            wlr_output_state_set_damage(state, &commit_damage);
            if (use_explicit_sync) {
                m_in_point = next_in_point;
                wlr_output_state_set_wait_timeline(state, m_in_timeline, m_in_point);
                wlr_output_state_set_signal_timeline(state, m_out_timeline, ++m_out_point);
                m_pending_out_point = m_out_point;
                for (const auto& item : items) {
                    if (!item.is_rect && item.buffer && item.texture &&
                        pixman_region32_not_empty(const_cast<pixman_region32_t*>(&item.visible_damage))) {
                        if (wlr_surface* surf = item.buffer->surface()) {
                            if (auto* sync_state = wlr_linux_drm_syncobj_v1_get_surface_state(surf)) {
                                wlr_linux_drm_syncobj_v1_state_add_release_point(sync_state, m_in_timeline, m_in_point,
                                                                                 m_output->event_loop);
                            }
                        }
                    }
                }
            }
        } else {
            rollback_gamma();
            damage_whole();
        }

        pixman_region32_fini(&remaining);
        pixman_region32_fini(&buf_bounds);
        pixman_region32_fini(&frame_damage);
        pixman_region32_fini(&commit_damage);
        wlr_buffer_unlock(buffer);
        return submitted;
    }

    void SceneOutput::send_frame_done(const timespec* when) noexcept {
        if (!m_output || !m_output->enabled || !m_scene.root() || !when) {
            return;
        }
        if (m_layout_output) {
            m_x = m_layout_output->x;
            m_y = m_layout_output->y;
        }
        int eff_w = 0;
        int eff_h = 0;
        wlr_output_effective_resolution(m_output, &eff_w, &eff_h);
        if (eff_w <= 0 || eff_h <= 0) {
            return;
        }
        const wlr_box out_box{.x = m_x, .y = m_y, .width = eff_w, .height = eff_h};

        std::vector<FrameDoneEntry> entries;
        collect_frame_done_entries(m_scene.root(), 0, 0, std::nullopt, std::nullopt, out_box, entries);

        pixman_region32_t occluded;
        pixman_region32_init(&occluded);

        for (auto it = entries.rbegin(); it != entries.rend(); ++it) {
            if (it->opaque_rect) {
                pixman_region32_t rect_reg;
                pixman_region32_init_rect(&rect_reg, it->opaque_box.x, it->opaque_box.y,
                                          static_cast<unsigned>(it->opaque_box.width),
                                          static_cast<unsigned>(it->opaque_box.height));
                if (it->round_clip && it->round_clip->radius > 0.0f) {
                    subtract_rounded_corners(&rect_reg, it->round_clip->box, it->round_clip->radius);
                }
                pixman_region32_union(&occluded, &occluded, &rect_reg);
                pixman_region32_fini(&rect_reg);
                continue;
            }
            const Buffer* b = it->buffer;
            if (!b || !b->surface()) {
                continue;
            }
            const bool is_primary = !b->primary_output() || b->primary_output() == m_output;
            if (is_primary) {
                pixman_region32_t vis_reg;
                pixman_region32_init_rect(&vis_reg, it->vis.x, it->vis.y, static_cast<unsigned>(it->vis.width),
                                          static_cast<unsigned>(it->vis.height));
                pixman_region32_subtract(&vis_reg, &vis_reg, &occluded);
                const bool visible = pixman_region32_not_empty(&vis_reg);
                pixman_region32_fini(&vis_reg);

                if (visible) {
                    wlr_surface_send_frame_done(b->surface(), when);
                }
            }

            if (b->opacity() >= 1.0f) {
                const wlr_surface* s = b->surface();
                if (pixman_region32_not_empty(const_cast<pixman_region32_t*>(&s->opaque_region)) &&
                    s->current.width == b->effective_width() && s->current.height == b->effective_height()) {
                    int bx = 0;
                    int by = 0;
                    static_cast<void>(b->coords(bx, by));
                    pixman_region32_t op;
                    pixman_region32_init(&op);
                    pixman_region32_copy(&op, const_cast<pixman_region32_t*>(&s->opaque_region));
                    pixman_region32_translate(&op, bx, by);
                    pixman_region32_t clip_r;
                    pixman_region32_init_rect(&clip_r, it->vis.x, it->vis.y, static_cast<unsigned>(it->vis.width),
                                              static_cast<unsigned>(it->vis.height));
                    pixman_region32_intersect(&op, &op, &clip_r);
                    if (it->round_clip && it->round_clip->radius > 0.0f) {
                        subtract_rounded_corners(&op, it->round_clip->box, it->round_clip->radius);
                    }
                    pixman_region32_union(&occluded, &occluded, &op);
                    pixman_region32_fini(&clip_r);
                    pixman_region32_fini(&op);
                }
            }
        }

        pixman_region32_fini(&occluded);
    }

}
