#include "frost/render/pass.hpp"
#include "frost/scene/graph.hpp"
#include "frost/scene.hpp"
#include "frost/util.hpp"

#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

namespace frost::scene {

    struct RenderItem {
        enum class Kind : uint8_t {
            Rect,
            Border,
            Shadow,
            Buffer,
        };

        Kind kind = Kind::Rect;
        const Rect* rect = nullptr;
        const Border* border = nullptr;
        const Shadow* shadow = nullptr;
        Buffer* buffer = nullptr;
        wlr_texture* texture = nullptr;
        wlr_box dst_box{};
        wlr_box caster_box{};
        wlr_box inner_box{};
        float outer_radius = 0.0f;
        float inner_radius = 0.0f;
        float corner_power = 2.0f;
        float shadow_softness = 0.0f;
        wlr_fbox src_box{};
        std::optional<wlr_box> clip_phys;
        std::optional<render::RoundClip> round_clip;
        bool clipped = false;
        bool has_opaque = false;
        bool fully_opaque = false;
        PixmanRegion opaque_phys;
        PixmanRegion visible_damage;
    };

    struct SceneOutputScratch {
        struct ZeroOpacityBuffer {
            const Buffer* buffer = nullptr;
            wlr_box vis_phys{};
            size_t item_index = 0;
        };

        struct FrameDoneEntry {
            const Buffer* buffer = nullptr;
            int origin_x = 0;
            int origin_y = 0;
            wlr_box vis{};
            bool opaque_rect = false;
            std::optional<RoundClip> round_clip;
        };

        std::vector<RenderItem> render_items;
        std::vector<ZeroOpacityBuffer> zero_opacity_buffers;
        std::vector<FrameDoneEntry> frame_done_entries;
        std::vector<wlr_surface*> frame_done_surfaces;
    };

    namespace {

        [[nodiscard]] bool box_overlaps_region(const PixmanRegion& region, const wlr_box& box) noexcept {
            if (box.width <= 0 || box.height <= 0) {
                return false;
            }
            const pixman_box32_t pbox{
                .x1 = box.x,
                .y1 = box.y,
                .x2 = box.x + box.width,
                .y2 = box.y + box.height,
            };
            return pixman_region32_contains_rectangle(region.get(), &pbox) != PIXMAN_REGION_OUT;
        }

        [[nodiscard]] wlr_surface* primary_surface_for_output(const Buffer* buffer, const wlr_output* output) noexcept {
            if (!buffer || !buffer->surface()) {
                return nullptr;
            }
            if (buffer->primary_output() && buffer->primary_output() != output) {
                return nullptr;
            }
            return buffer->surface();
        }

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
            PixmanRegion rem(box);
            pixman_region32_subtract(rem.get(), rem.get(), const_cast<pixman_region32_t*>(region));
            return !rem.not_empty();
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

        void clip_opaque_to_round_box(pixman_region32_t* opaque, const wlr_box& box, float radius) noexcept {
            PixmanRegion rc_reg(box);
            pixman_region32_intersect(opaque, opaque, rc_reg.get());
            subtract_rounded_corners(opaque, box, radius);
        }

        void clip_opaque_to_round_clip(pixman_region32_t* opaque, const RoundClip& rc) noexcept {
            clip_opaque_to_round_box(opaque, rc.box, rc.radius + (rc.border_overlap ? 0.5f : 0.0f));
        }

        void clip_opaque_to_round_clip(pixman_region32_t* opaque, const render::RoundClip& rc) noexcept {
            clip_opaque_to_round_box(opaque, rc.box, rc.radius + rc.expand);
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

        [[nodiscard]] bool clip_box_to_output(const wlr_box& full_lbox, const std::optional<wlr_box>& eff_clip,
                                              const std::optional<wlr_box>& node_clip, const wlr_box& out_box,
                                              wlr_box& vis) noexcept {
            wlr_box lbox = full_lbox;
            if (eff_clip && !wlr_box_intersection(&lbox, &lbox, &*eff_clip)) {
                return false;
            }
            if (node_clip) {
                wlr_box nclip = *node_clip;
                nclip.x += full_lbox.x;
                nclip.y += full_lbox.y;
                if (!wlr_box_intersection(&lbox, &lbox, &nclip)) {
                    return false;
                }
            }
            return wlr_box_intersection(&vis, &lbox, &out_box);
        }

        template <typename OnRect, typename OnBorder, typename OnShadow, typename OnBuffer>
        void walk_visible_nodes(const Tree* tree, int origin_x, int origin_y, const std::optional<wlr_box>& clip_box,
                                const std::optional<RoundClip>& round_clip, const wlr_box& out_box,
                                wlr_output* sync_enter_output, const OnRect& on_rect, const OnBorder& on_border,
                                const OnShadow& on_shadow, const OnBuffer& on_buffer) {
            std::optional<wlr_box> eff_clip = clip_box;
            if (tree->clip() && !intersect_clip_box(eff_clip, *tree->clip(), origin_x, origin_y, eff_clip)) {
                if (sync_enter_output) {
                    notify_leaves_for_disabled(tree, sync_enter_output);
                }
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
                    if (sync_enter_output) {
                        if (child->type() == NodeType::Tree) {
                            notify_leaves_for_disabled(static_cast<const Tree*>(child), sync_enter_output);
                        } else if (child->type() == NodeType::Buffer) {
                            static_cast<Buffer*>(child)->sync_output_enter(sync_enter_output, false);
                        }
                    }
                    continue;
                }
                const int cx = origin_x + child->x();
                const int cy = origin_y + child->y();

                if (child->type() == NodeType::Tree) {
                    walk_visible_nodes(static_cast<const Tree*>(child), cx, cy, eff_clip, eff_round, out_box,
                                       sync_enter_output, on_rect, on_border, on_shadow, on_buffer);
                } else if (child->type() == NodeType::Rect) {
                    const auto* r = static_cast<const Rect*>(child);
                    if (r->width() <= 0 || r->height() <= 0 || r->color()[3] <= 0.0f) {
                        continue;
                    }
                    const wlr_box full_lbox{.x = cx, .y = cy, .width = r->width(), .height = r->height()};
                    wlr_box vis{};
                    if (!clip_box_to_output(full_lbox, eff_clip, r->clip(), out_box, vis)) {
                        continue;
                    }
                    if (eff_round && eff_round->radius > 0.0f) {
                        const wlr_box rbounds = round_clip_bounds(*eff_round);
                        if (!wlr_box_intersection(&vis, &vis, &rbounds)) {
                            continue;
                        }
                    }
                    on_rect(r, vis, eff_round);
                } else if (child->type() == NodeType::Border) {
                    const auto* b = static_cast<const Border*>(child);
                    if (b->width() <= 0 || b->height() <= 0 || b->border_width() <= 0 || b->color()[3] <= 0.0f) {
                        continue;
                    }
                    const wlr_box full_lbox{.x = cx, .y = cy, .width = b->width(), .height = b->height()};
                    wlr_box vis{};
                    if (!clip_box_to_output(full_lbox, eff_clip, b->clip(), out_box, vis)) {
                        continue;
                    }
                    on_border(b, full_lbox, vis);
                } else if (child->type() == NodeType::Shadow) {
                    const auto* s = static_cast<const Shadow*>(child);
                    if (s->width() <= 0 || s->height() <= 0 || s->caster_box().width <= 0 ||
                        s->caster_box().height <= 0 || s->softness() <= 0.0f || s->color()[3] <= 0.0f) {
                        continue;
                    }
                    const wlr_box full_lbox{.x = cx, .y = cy, .width = s->width(), .height = s->height()};
                    wlr_box vis{};
                    if (!clip_box_to_output(full_lbox, eff_clip, s->clip(), out_box, vis)) {
                        continue;
                    }
                    on_shadow(s, full_lbox, vis);
                } else if (child->type() == NodeType::Buffer) {
                    auto* b = static_cast<Buffer*>(child);
                    const int bw = b->effective_width();
                    const int bh = b->effective_height();
                    if (!b->raw_buffer() || bw <= 0 || bh <= 0) {
                        if (sync_enter_output) {
                            b->sync_output_enter(sync_enter_output, false);
                        }
                        continue;
                    }

                    const wlr_box full_lbox{.x = cx, .y = cy, .width = bw, .height = bh};
                    wlr_box clipped_lbox = full_lbox;
                    bool clipped = false;
                    if (eff_clip) {
                        if (!wlr_box_intersection(&clipped_lbox, &full_lbox, &*eff_clip)) {
                            if (sync_enter_output) {
                                b->sync_output_enter(sync_enter_output, false);
                            }
                            continue;
                        }
                        clipped = !wlr_box_equal(&clipped_lbox, &full_lbox);
                    }
                    if (eff_round && eff_round->radius > 0.0f) {
                        const wlr_box rbounds = round_clip_bounds(*eff_round);
                        if (!wlr_box_intersection(&clipped_lbox, &clipped_lbox, &rbounds)) {
                            if (sync_enter_output) {
                                b->sync_output_enter(sync_enter_output, false);
                            }
                            continue;
                        }
                        clipped = clipped || !wlr_box_equal(&clipped_lbox, &full_lbox);
                    }

                    wlr_box vis{};
                    if (!wlr_box_intersection(&vis, &clipped_lbox, &out_box)) {
                        if (sync_enter_output) {
                            b->sync_output_enter(sync_enter_output, false);
                        }
                        continue;
                    }

                    if (sync_enter_output) {
                        b->sync_output_enter(sync_enter_output, true, vis.width * vis.height);
                    }
                    on_buffer(b, full_lbox, vis, clipped, eff_round);
                }
            }
        }

        void collect_items(const Tree* tree, const wlr_box& out_box, wlr_output* wlr_out, int eff_px_w, int eff_px_h,
                           const wlr_box& out_phys_box, std::vector<RenderItem>& out_items,
                           std::vector<SceneOutputScratch::ZeroOpacityBuffer>& zero_opacity) {
            const float scale = wlr_out->scale;
            const wl_output_transform transform = wlr_out->transform;

            auto on_rect = [&](const Rect* r, const wlr_box& vis, const std::optional<RoundClip>& eff_round) {
                const wlr_box local{
                    .x = vis.x - out_box.x,
                    .y = vis.y - out_box.y,
                    .width = vis.width,
                    .height = vis.height,
                };
                RenderItem& item = out_items.emplace_back();
                item.kind = RenderItem::Kind::Rect;
                item.rect = r;
                item.dst_box = logical_to_phys_box(local, scale, transform, eff_px_w, eff_px_h);
                item.has_opaque = r->color()[3] >= 1.0f;
                item.fully_opaque = item.has_opaque;
                if (item.has_opaque && item.dst_box.width > 0 && item.dst_box.height > 0) {
                    pixman_region32_union_rect(item.opaque_phys.get(), item.opaque_phys.get(), item.dst_box.x,
                                               item.dst_box.y, static_cast<unsigned>(item.dst_box.width),
                                               static_cast<unsigned>(item.dst_box.height));
                }
                if (eff_round && eff_round->radius > 0.0f) {
                    item.round_clip = make_render_round_clip(*eff_round, out_box, scale, transform, eff_px_w, eff_px_h);
                    if (item.has_opaque) {
                        clip_opaque_to_round_clip(item.opaque_phys.get(), *item.round_clip);
                        item.has_opaque = item.opaque_phys.not_empty();
                        item.fully_opaque = false;
                    }
                }
            };

            auto on_border = [&](const Border* b, const wlr_box& full_lbox, const wlr_box& vis) {
                const int bw = b->border_width();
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
                RenderItem& item = out_items.emplace_back();
                item.kind = RenderItem::Kind::Border;
                item.border = b;
                item.dst_box = logical_to_phys_box(full_local, scale, transform, eff_px_w, eff_px_h);
                if (inner_local.width > 0 && inner_local.height > 0) {
                    item.inner_box = logical_to_phys_box(inner_local, scale, transform, eff_px_w, eff_px_h);
                }
                const float in_r = b->corner_radius();
                item.inner_radius = in_r * scale;
                item.outer_radius = (in_r > 0.0f) ? ((in_r + static_cast<float>(bw)) * scale) : 0.0f;
                item.corner_power = b->corner_power();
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
            };

            auto on_shadow = [&](const Shadow* s, const wlr_box& full_lbox, const wlr_box& vis) {
                const wlr_box full_local{
                    .x = full_lbox.x - out_box.x,
                    .y = full_lbox.y - out_box.y,
                    .width = full_lbox.width,
                    .height = full_lbox.height,
                };
                const wlr_box& cb = s->caster_box();
                const wlr_box caster_local{
                    .x = full_local.x + cb.x,
                    .y = full_local.y + cb.y,
                    .width = cb.width,
                    .height = cb.height,
                };
                const wlr_box& kb = s->cutout_box();
                const wlr_box cutout_local{
                    .x = full_local.x + kb.x,
                    .y = full_local.y + kb.y,
                    .width = kb.width,
                    .height = kb.height,
                };

                RenderItem& item = out_items.emplace_back();
                item.kind = RenderItem::Kind::Shadow;
                item.shadow = s;
                item.dst_box = logical_to_phys_box(full_local, scale, transform, eff_px_w, eff_px_h);
                item.caster_box = logical_to_phys_box(caster_local, scale, transform, eff_px_w, eff_px_h);
                if (cutout_local.width > 0 && cutout_local.height > 0) {
                    item.inner_box = logical_to_phys_box(cutout_local, scale, transform, eff_px_w, eff_px_h);
                }
                item.outer_radius = s->caster_radius() * scale;
                item.inner_radius = s->cutout_radius() * scale;
                item.corner_power = s->corner_power();
                item.shadow_softness = s->softness() * scale;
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
            };

            auto on_buffer = [&](Buffer* b, const wlr_box& full_lbox, const wlr_box& vis, bool clipped,
                                 const std::optional<RoundClip>& eff_round) {
                if (b->opacity() <= 0.0f) {
                    if (b->surface()) {
                        const wlr_box vis_local{
                            .x = vis.x - out_box.x,
                            .y = vis.y - out_box.y,
                            .width = vis.width,
                            .height = vis.height,
                        };
                        wlr_box vis_phys = logical_to_phys_box(vis_local, scale, transform, eff_px_w, eff_px_h);
                        if (wlr_box_intersection(&vis_phys, &vis_phys, &out_phys_box)) {
                            zero_opacity.push_back({
                                .buffer = b,
                                .vis_phys = vis_phys,
                                .item_index = out_items.size(),
                            });
                        }
                    }
                    return;
                }

                const wlr_box full_local{
                    .x = full_lbox.x - out_box.x,
                    .y = full_lbox.y - out_box.y,
                    .width = full_lbox.width,
                    .height = full_lbox.height,
                };
                RenderItem& item = out_items.emplace_back();
                item.kind = RenderItem::Kind::Buffer;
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
                    item.round_clip = make_render_round_clip(*eff_round, out_box, scale, transform, eff_px_w, eff_px_h);
                }

                if (b->opacity() >= 1.0f && b->surface()) {
                    const wlr_surface* s = b->surface();
                    if (pixman_region32_not_empty(const_cast<pixman_region32_t*>(&s->opaque_region)) &&
                        s->current.width == full_lbox.width && s->current.height == full_lbox.height) {
                        PixmanRegion op;
                        pixman_region32_copy(op.get(), const_cast<pixman_region32_t*>(&s->opaque_region));
                        pixman_region32_translate(op.get(), full_local.x, full_local.y);
                        if (clipped) {
                            PixmanRegion c_reg(vis.x - out_box.x, vis.y - out_box.y, vis.width, vis.height);
                            pixman_region32_intersect(op.get(), op.get(), c_reg.get());
                        }
                        PixmanRegion op_scaled;
                        scale_region_inward(op_scaled.get(), op.get(), scale);
                        wlr_region_transform(item.opaque_phys.get(), op_scaled.get(),
                                             wlr_output_transform_invert(transform), eff_px_w, eff_px_h);
                        if (item.round_clip) {
                            clip_opaque_to_round_clip(item.opaque_phys.get(), *item.round_clip);
                        }
                        item.has_opaque = item.opaque_phys.not_empty();
                        item.fully_opaque = !item.round_clip && item.has_opaque &&
                                            region_covers_box(item.opaque_phys.get(), item.dst_box);
                    }
                }
            };

            walk_visible_nodes(tree, 0, 0, std::nullopt, std::nullopt, out_box, wlr_out, on_rect, on_border, on_shadow,
                               on_buffer);
        }

        [[nodiscard]] PixmanRegion compute_visible_damage_and_frame_done(
            std::span<RenderItem> items, std::span<const SceneOutputScratch::ZeroOpacityBuffer> zero_opacity,
            PixmanRegion& frame_damage, const wlr_box& out_phys_box, const wlr_output* output,
            std::vector<wlr_surface*>& frame_done_surfaces) {
            PixmanRegion remaining;
            pixman_region32_copy(remaining.get(), frame_damage.get());
            PixmanRegion unoccluded(out_phys_box);
            size_t zero_idx = zero_opacity.size();

            auto collect_zero_opacity_at = [&](size_t pos) {
                while (zero_idx > 0 && zero_opacity[zero_idx - 1].item_index == pos) {
                    --zero_idx;
                    if (!unoccluded.not_empty()) {
                        continue;
                    }
                    const auto& z = zero_opacity[zero_idx];
                    if (wlr_surface* surf = primary_surface_for_output(z.buffer, output);
                        surf && box_overlaps_region(unoccluded, z.vis_phys)) {
                        frame_done_surfaces.push_back(surf);
                    }
                }
            };

            collect_zero_opacity_at(items.size());

            for (size_t i = items.size(); i-- > 0;) {
                const bool need_damage = remaining.not_empty();
                const bool need_frame_done = unoccluded.not_empty();
                if (!need_damage && !need_frame_done) {
                    break;
                }

                auto& item = items[i];
                const wlr_box& clip_box = item.clip_phys ? *item.clip_phys : item.dst_box;

                if (need_frame_done && item.kind == RenderItem::Kind::Buffer) {
                    if (wlr_surface* surf = primary_surface_for_output(item.buffer, output)) {
                        wlr_box vis_phys{};
                        if (wlr_box_intersection(&vis_phys, &clip_box, &out_phys_box) &&
                            box_overlaps_region(unoccluded, vis_phys)) {
                            frame_done_surfaces.push_back(surf);
                        }
                    }
                }

                if (need_damage && (item.kind != RenderItem::Kind::Buffer || item.texture) && clip_box.width > 0 &&
                    clip_box.height > 0) {
                    PixmanRegion item_bounds(clip_box);
                    if (item.kind == RenderItem::Kind::Border || item.kind == RenderItem::Kind::Shadow) {
                        subtract_hollow_cutout(item_bounds.get(), item.inner_box, item.inner_radius);
                    }
                    pixman_region32_intersect(item.visible_damage.get(), remaining.get(), item_bounds.get());
                }

                if (item.has_opaque && item.opaque_phys.not_empty()) {
                    if (need_damage) {
                        pixman_region32_subtract(remaining.get(), remaining.get(), item.opaque_phys.get());
                    }
                    if (need_frame_done) {
                        pixman_region32_subtract(unoccluded.get(), unoccluded.get(), item.opaque_phys.get());
                    }
                }

                collect_zero_opacity_at(i);
            }
            return remaining;
        }

        void collect_frame_done_entries(const Tree* tree, const wlr_box& out_box,
                                        std::vector<SceneOutputScratch::FrameDoneEntry>& out) {
            auto on_rect = [&](const Rect* r, const wlr_box& vis, const std::optional<RoundClip>& eff_round) {
                if (r->color()[3] < 1.0f) {
                    return;
                }
                out.push_back({
                    .buffer = nullptr,
                    .vis = vis,
                    .opaque_rect = true,
                    .round_clip = eff_round,
                });
            };

            auto on_border = [](const Border* /*b*/, const wlr_box& /*full_lbox*/, const wlr_box& /*vis*/) {};
            auto on_shadow = [](const Shadow* /*s*/, const wlr_box& /*full_lbox*/, const wlr_box& /*vis*/) {};

            auto on_buffer = [&](const Buffer* b, const wlr_box& full_lbox, const wlr_box& vis, bool /*clipped*/,
                                 const std::optional<RoundClip>& eff_round) {
                out.push_back({
                    .buffer = b,
                    .origin_x = full_lbox.x,
                    .origin_y = full_lbox.y,
                    .vis = vis,
                    .opaque_rect = false,
                    .round_clip = eff_round,
                });
            };

            walk_visible_nodes(tree, 0, 0, std::nullopt, std::nullopt, out_box, nullptr, on_rect, on_border, on_shadow,
                               on_buffer);
        }

        constexpr float k_pq_sdr_luminance_mult = 10000.0f / 203.0f;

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

    SceneOutput::SceneOutput(Scene& scene, wlr_output* output)
        : m_scene(scene), m_output(output), m_scratch(std::make_unique<SceneOutputScratch>()) {
        wlr_damage_ring_init(&m_damage_ring);
        m_listeners.listen(&output->events.commit, this, &SceneOutput::on_output_commit);
        m_listeners.listen(&output->events.damage, this, &SceneOutput::on_output_damage);
        m_listeners.listen(&output->events.needs_frame, this, &SceneOutput::on_output_needs_frame);
        m_output_destroy.connect_once(&output->events.destroy, this, &SceneOutput::on_output_destroy);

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
        m_feedback_destroy.reset();
        m_layout_destroy.reset();
        m_output_destroy.reset();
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

    void SceneOutput::fail_gamma_control() noexcept {
        clear_sw_gamma_transform();
        if (wlr_gamma_control_v1* ctrl = std::exchange(m_gamma_control, nullptr)) {
            wlr_gamma_control_v1_send_failed_and_destroy(ctrl);
        }
    }

    bool SceneOutput::apply_gamma_control(wlr_output_state* state) noexcept {
        if (!m_gamma_dirty) {
            return false;
        }
        m_gamma_dirty = false;
        clear_sw_gamma_transform();
        const size_t hw_gamma_size = wlr_output_get_gamma_size(m_output);
        if (m_gamma_control) {
            if (hw_gamma_size > 0) {
                if (!wlr_gamma_control_v1_apply(m_gamma_control, state)) {
                    fail_gamma_control();
                    return false;
                }
                m_pending_gamma_commit = true;
                return true;
            }
            m_sw_gamma_transform = wlr_gamma_control_v1_get_color_transform(m_gamma_control);
            if (!m_sw_gamma_transform) {
                fail_gamma_control();
            }
            return false;
        }
        if (hw_gamma_size > 0) {
            wlr_gamma_control_v1_apply(nullptr, state);
            m_pending_gamma_commit = true;
            return true;
        }
        return false;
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

    void SceneOutput::invalidate_frame_done_cache() noexcept {
        m_frame_done_valid = false;
        m_scratch->frame_done_surfaces.clear();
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
        m_feedback_destroy.reset();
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
                m_feedback_destroy.connect_once(&surface->events.destroy, [this](void*) {
                    m_scanout_feedback_surface = nullptr;
                    m_scanout_feedback_debounce = 0;
                });
            }
            wlr_linux_dmabuf_feedback_v1_finish(&feedback);
        }
    }

    void SceneOutput::set_layout_output(wlr_output_layout_output* layout_output) noexcept {
        invalidate_frame_done_cache();
        m_layout_destroy.reset();
        m_layout_output = layout_output;
        if (m_layout_output) {
            set_position(m_layout_output->x, m_layout_output->y);
            m_layout_destroy.connect_once(&m_layout_output->events.destroy, [this](void*) {
                m_layout_output = nullptr;
                invalidate_frame_done_cache();
            });
        }
    }

    void SceneOutput::set_position(int x, int y) noexcept {
        if (m_x != x || m_y != y) {
            m_x = x;
            m_y = y;
            invalidate_frame_done_cache();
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
        if (m_layout_output && (m_x != m_layout_output->x || m_y != m_layout_output->y)) {
            m_x = m_layout_output->x;
            m_y = m_layout_output->y;
            invalidate_frame_done_cache();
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
            invalidate_frame_done_cache();
            if (m_output && m_scene.root()) {
                notify_leaves_for_disabled(m_scene.root(), m_output);
            }
            note_scanout_candidate(nullptr);
            m_prev_scanout = false;
            return;
        }

        constexpr uint32_t geometry_mask =
            WLR_OUTPUT_STATE_MODE | WLR_OUTPUT_STATE_TRANSFORM | WLR_OUTPUT_STATE_SCALE | WLR_OUTPUT_STATE_ENABLED;
        if ((event->state->committed & geometry_mask) != 0) {
            invalidate_frame_done_cache();
        }

        constexpr uint32_t full_damage_mask = geometry_mask | WLR_OUTPUT_STATE_COLOR_TRANSFORM |
                                              WLR_OUTPUT_STATE_IMAGE_DESCRIPTION | WLR_OUTPUT_STATE_RENDER_FORMAT;
        if ((event->state->committed & full_damage_mask) != 0) {
            damage_whole();
        }
    }

    void SceneOutput::on_output_damage(const wlr_output_event_damage* event) {
        if (!event || !event->damage || !m_output || !m_output->enabled) {
            return;
        }
        wlr_damage_ring_add(&m_damage_ring, event->damage);
        wlr_output_schedule_frame(m_output);
    }

    void SceneOutput::on_output_needs_frame() {
        if (m_output && m_output->enabled) {
            wlr_output_schedule_frame(m_output);
        }
    }

    void SceneOutput::on_output_destroy() {
        invalidate_frame_done_cache();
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
                fail_gamma_control();
            } else {
                m_gamma_dirty = true;
            }
        }
        m_pending_gamma_commit = false;
        damage_whole();
    }

    bool SceneOutput::try_direct_scanout(wlr_output_state* state, std::span<const RenderItem> items, int phys_w,
                                         int phys_h, wlr_surface*& candidate_surface) noexcept {
        candidate_surface = nullptr;
        constexpr uint32_t scanout_blocked_mask =
            WLR_OUTPUT_STATE_MODE | WLR_OUTPUT_STATE_ENABLED | WLR_OUTPUT_STATE_RENDER_FORMAT;
        if ((state->committed & scanout_blocked_mask) != 0 || m_sw_gamma_transform || m_output->image_description ||
            !wlr_output_is_direct_scanout_allowed(m_output) || items.empty() ||
            items.back().kind != RenderItem::Kind::Buffer || !items.back().buffer) {
            return false;
        }

        const auto& top = items.back();
        wlr_buffer* scan_buf = top.buffer->raw_buffer();
        if (auto* client_buf = scan_buf ? wlr_client_buffer_get(scan_buf) : nullptr;
            client_buf && client_buf->source && client_buf->source->n_locks > 0) {
            scan_buf = client_buf->source;
        }
        const bool covers_full =
            top.dst_box.x == 0 && top.dst_box.y == 0 && top.dst_box.width == phys_w && top.dst_box.height == phys_h;
        if (!scan_buf || !covers_full || top.clipped || !top.fully_opaque || top.buffer->opacity() < 1.0f ||
            top.buffer->transform() != m_output->transform || scan_buf->width != phys_w || scan_buf->height != phys_h ||
            !is_default_scanout_color(top.buffer)) {
            return false;
        }

        const bool full_src =
            wlr_fbox_empty(&top.src_box) || (top.src_box.x == 0.0 && top.src_box.y == 0.0 &&
                                             top.src_box.width == static_cast<double>(scan_buf->width) &&
                                             top.src_box.height == static_cast<double>(scan_buf->height));
        if (!full_src) {
            return false;
        }

        wlr_drm_syncobj_timeline* wait_timeline = nullptr;
        uint64_t wait_point = 0;
        wlr_linux_drm_syncobj_surface_v1_state* sync_state = nullptr;
        candidate_surface = top.buffer->surface();
        if (candidate_surface) {
            sync_state = wlr_linux_drm_syncobj_v1_get_surface_state(candidate_surface);
            if (sync_state && sync_state->acquire_timeline) {
                if (!m_output->backend || !m_output->backend->features.timeline || !m_out_timeline) {
                    return false;
                }
                wait_timeline = sync_state->acquire_timeline;
                wait_point = sync_state->acquire_point;
            }
        }

        wlr_output_state pending;
        wlr_output_state_init(&pending);
        if (wlr_output_state_copy(&pending, state)) {
            if (wait_timeline) {
                wlr_output_state_set_wait_timeline(&pending, wait_timeline, wait_point);
            }
            bool set_signal_timeline = false;
            uint64_t next_out_point = 0;
            if (m_out_timeline && wait_timeline && sync_state) {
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
                note_scanout_candidate(candidate_surface);
                if (candidate_surface) {
                    wlr_presentation_surface_scanned_out_on_output(candidate_surface, m_output);
                    if (set_signal_timeline && sync_state) {
                        wlr_linux_drm_syncobj_v1_state_add_release_point(sync_state, m_out_timeline, m_out_point,
                                                                         m_output->event_loop);
                    }
                }
                m_prev_scanout = true;
                m_force_damage = false;
                pixman_region32_clear(&m_damage_ring.current);
                return true;
            }
        }
        wlr_output_state_finish(&pending);
        return false;
    }

    void SceneOutput::record_render_pass(wlr_render_pass* pass, std::span<RenderItem> items,
                                         pixman_region32_t* remaining, pixman_region32_t* frame_damage,
                                         wlr_buffer* buffer) const noexcept {
        if (pixman_region32_not_empty(remaining)) {
            wlr_render_rect_options bg{};
            bg.box = {.x = 0, .y = 0, .width = buffer->width, .height = buffer->height};
            bg.color = {.r = 0.0f, .g = 0.0f, .b = 0.0f, .a = 1.0f};
            bg.clip = remaining;
            bg.blend_mode = WLR_RENDER_BLEND_MODE_NONE;
            wlr_render_pass_add_rect(pass, &bg);
        }

        auto* frost_pass = render::Pass::from_wlr(pass);
        for (auto& item : items) {
            if (!item.visible_damage.not_empty()) {
                continue;
            }
            if (item.kind == RenderItem::Kind::Border && item.border) {
                const auto& c = item.border->color();
                if (frost_pass) {
                    const render::BorderOptions bopts{
                        .outer_box = item.dst_box,
                        .inner_box = item.inner_box,
                        .color = {.r = c[0], .g = c[1], .b = c[2], .a = c[3]},
                        .clip = item.visible_damage.get(),
                        .outer_radius = item.outer_radius,
                        .inner_radius = item.inner_radius,
                        .power = item.corner_power,
                    };
                    frost_pass->add_border(bopts);
                }
            } else if (item.kind == RenderItem::Kind::Shadow && item.shadow) {
                const auto& c = item.shadow->color();
                if (frost_pass) {
                    const render::ShadowOptions sopts{
                        .outer_box = item.dst_box,
                        .caster_box = item.caster_box,
                        .cutout_box = item.inner_box,
                        .color = {.r = c[0], .g = c[1], .b = c[2], .a = c[3]},
                        .clip = item.visible_damage.get(),
                        .caster_radius = item.outer_radius,
                        .cutout_radius = item.inner_radius,
                        .power = item.corner_power,
                        .softness = item.shadow_softness,
                    };
                    frost_pass->add_shadow(sopts);
                }
            } else if (item.kind == RenderItem::Kind::Rect && item.rect) {
                const auto& c = item.rect->color();
                wlr_render_rect_options ropts{};
                ropts.box = item.dst_box;
                ropts.color = {.r = c[0], .g = c[1], .b = c[2], .a = c[3]};
                ropts.clip = item.visible_damage.get();
                ropts.blend_mode = (c[3] >= 1.0f && !item.round_clip) ? WLR_RENDER_BLEND_MODE_NONE
                                                                      : WLR_RENDER_BLEND_MODE_PREMULTIPLIED;
                if (frost_pass && item.round_clip) {
                    frost_pass->add_rect(ropts, &*item.round_clip);
                } else {
                    wlr_render_pass_add_rect(pass, &ropts);
                }
            } else if (item.kind == RenderItem::Kind::Buffer && item.buffer && item.texture) {
                const float alpha = item.buffer->opacity();
                const auto tf = item.buffer->transfer_function();
                const auto& primaries = item.buffer->primaries();
                wlr_render_texture_options topts{
                    .texture = item.texture,
                    .src_box = item.src_box,
                    .dst_box = item.dst_box,
                    .alpha = &alpha,
                    .clip = item.visible_damage.get(),
                    .transform = wlr_output_transform_compose(wlr_output_transform_invert(item.buffer->transform()),
                                                              m_output->transform),
                    .filter_mode = item.buffer->filter_mode(),
                    .blend_mode = WLR_RENDER_BLEND_MODE_PREMULTIPLIED,
                    .transfer_function = tf,
                    .primaries = primaries ? &*primaries : nullptr,
                    .color_encoding = item.buffer->color_encoding(),
                    .color_range = item.buffer->color_range(),
                    .luminance_multiplier =
                        (tf == WLR_COLOR_TRANSFER_FUNCTION_ST2084_PQ) ? &k_pq_sdr_luminance_mult : nullptr,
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

                if (item.has_opaque && item.opaque_phys.not_empty()) {
                    PixmanRegion opaque_part;
                    PixmanRegion translucent_part;
                    pixman_region32_intersect(opaque_part.get(), item.visible_damage.get(), item.opaque_phys.get());
                    pixman_region32_subtract(translucent_part.get(), item.visible_damage.get(), item.opaque_phys.get());

                    if (opaque_part.not_empty()) {
                        topts.clip = opaque_part.get();
                        topts.blend_mode = WLR_RENDER_BLEND_MODE_NONE;
                        draw_tex(nullptr);
                        topts.wait_timeline = nullptr;
                        topts.wait_point = 0;
                    }
                    if (translucent_part.not_empty()) {
                        topts.clip = translucent_part.get();
                        topts.blend_mode = WLR_RENDER_BLEND_MODE_PREMULTIPLIED;
                        draw_tex(rc);
                    }
                } else {
                    draw_tex(rc);
                }
            }
        }

        wlr_output_add_software_cursors_to_render_pass(m_output, pass, frame_damage);
    }

    void SceneOutput::attach_sync_timelines(wlr_output_state* state, std::span<const RenderItem> items,
                                            uint64_t next_in_point) noexcept {
        m_in_point = next_in_point;
        wlr_output_state_set_wait_timeline(state, m_in_timeline, m_in_point);
        for (const auto& item : items) {
            if (item.kind == RenderItem::Kind::Buffer && item.buffer && item.texture &&
                item.visible_damage.not_empty()) {
                if (wlr_surface* surf = item.buffer->surface()) {
                    if (auto* sync_state = wlr_linux_drm_syncobj_v1_get_surface_state(surf)) {
                        wlr_linux_drm_syncobj_v1_state_add_release_point(sync_state, m_in_timeline, m_in_point,
                                                                         m_output->event_loop);
                    }
                }
            }
        }
    }

    bool SceneOutput::build_state(wlr_output_state* state) {
        invalidate_frame_done_cache();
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
        const wlr_box out_phys_box{.x = 0, .y = 0, .width = phys_w, .height = phys_h};

        const bool gamma_applied_this_build = apply_gamma_control(state);
        auto rollback_gamma = [&] noexcept {
            if (gamma_applied_this_build) {
                m_gamma_dirty = true;
                m_pending_gamma_commit = false;
            }
        };

        struct ScratchGuard {
            explicit ScratchGuard(SceneOutputScratch& s) noexcept : scratch(s) {
                scratch.render_items.clear();
                scratch.zero_opacity_buffers.clear();
            }
            ScratchGuard(const ScratchGuard&) = delete;
            ScratchGuard& operator=(const ScratchGuard&) = delete;
            ~ScratchGuard() {
                scratch.render_items.clear();
                scratch.zero_opacity_buffers.clear();
            }
            SceneOutputScratch& scratch;
        };
        const ScratchGuard scratch_guard(*m_scratch);

        auto& items = m_scratch->render_items;
        auto& zero_opacity = m_scratch->zero_opacity_buffers;
        if (m_scene.root()) {
            collect_items(m_scene.root(), out_box, m_output, eff_px_w, eff_px_h, out_phys_box, items, zero_opacity);
        }

        wlr_surface* scanout_candidate_surface = nullptr;
        if (try_direct_scanout(state, items, phys_w, phys_h, scanout_candidate_surface)) {
            for (auto it = zero_opacity.rbegin(); it != zero_opacity.rend(); ++it) {
                if (it->item_index != items.size()) {
                    break;
                }
                if (wlr_surface* surf = primary_surface_for_output(it->buffer, m_output)) {
                    m_scratch->frame_done_surfaces.push_back(surf);
                }
            }
            if (wlr_surface* surf = primary_surface_for_output(items.back().buffer, m_output)) {
                m_scratch->frame_done_surfaces.push_back(surf);
            }
            m_frame_done_generation = m_scene.generation();
            m_frame_done_valid = true;
            return true;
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

        PixmanRegion commit_damage;
        pixman_region32_copy(commit_damage.get(), &m_damage_ring.current);

        PixmanRegion frame_damage;
        wlr_damage_ring_rotate_buffer(&m_damage_ring, buffer, frame_damage.get());

        if (m_force_damage) {
            m_force_damage = false;
            pixman_region32_union_rect(frame_damage.get(), frame_damage.get(), 0, 0,
                                       static_cast<unsigned>(buffer->width), static_cast<unsigned>(buffer->height));
            pixman_region32_union_rect(commit_damage.get(), commit_damage.get(), 0, 0,
                                       static_cast<unsigned>(buffer->width), static_cast<unsigned>(buffer->height));
        }

        PixmanRegion buf_bounds(0, 0, buffer->width, buffer->height);
        pixman_region32_intersect(frame_damage.get(), frame_damage.get(), buf_bounds.get());
        pixman_region32_intersect(commit_damage.get(), commit_damage.get(), buf_bounds.get());

        for (auto& item : items) {
            if (item.kind == RenderItem::Kind::Buffer && item.buffer) {
                item.texture = item.buffer->acquire_texture(m_output->renderer);
                if (!item.texture) {
                    item.has_opaque = false;
                    item.fully_opaque = false;
                }
            }
        }

        PixmanRegion remaining = compute_visible_damage_and_frame_done(items, zero_opacity, frame_damage, out_phys_box,
                                                                       m_output, m_scratch->frame_done_surfaces);
        m_frame_done_generation = m_scene.generation();
        m_frame_done_valid = true;

        wlr_buffer_pass_options pass_opts{};
        pass_opts.color_transform = m_sw_gamma_transform;
        const bool use_explicit_sync = (m_in_timeline != nullptr);
        const uint64_t next_in_point = use_explicit_sync ? (m_in_point + 1) : 0;
        if (use_explicit_sync) {
            pass_opts.signal_timeline = m_in_timeline;
            pass_opts.signal_point = next_in_point;
        }

        wlr_render_pass* pass = wlr_renderer_begin_buffer_pass(m_output->renderer, buffer, &pass_opts);
        if (!pass && m_sw_gamma_transform) {
            fail_gamma_control();
            pass_opts.color_transform = nullptr;
            pass = wlr_renderer_begin_buffer_pass(m_output->renderer, buffer, &pass_opts);
        }
        if (!pass) {
            wlr_buffer_unlock(buffer);
            rollback_gamma();
            damage_whole();
            return false;
        }

        record_render_pass(pass, items, remaining.get(), frame_damage.get(), buffer);

        const bool submitted = wlr_render_pass_submit(pass);
        if (submitted) {
            wlr_output_state_set_buffer(state, buffer);
            wlr_output_state_set_damage(state, commit_damage.get());
            if (use_explicit_sync) {
                attach_sync_timelines(state, items, next_in_point);
            }
        } else {
            if (m_sw_gamma_transform) {
                fail_gamma_control();
            }
            rollback_gamma();
            damage_whole();
        }

        wlr_buffer_unlock(buffer);
        return submitted;
    }

    void SceneOutput::send_frame_done(const timespec* when) noexcept {
        const bool had_cache = std::exchange(m_frame_done_valid, false);
        if (!m_output || !m_output->enabled || !m_scene.root() || !when) {
            m_scratch->frame_done_surfaces.clear();
            return;
        }
        bool use_cache = had_cache && m_frame_done_generation == m_scene.generation();
        if (m_layout_output && (m_x != m_layout_output->x || m_y != m_layout_output->y)) {
            m_x = m_layout_output->x;
            m_y = m_layout_output->y;
            use_cache = false;
        }
        if (use_cache) {
            for (wlr_surface* surf : m_scratch->frame_done_surfaces) {
                wlr_surface_send_frame_done(surf, when);
            }
            m_scratch->frame_done_surfaces.clear();
            return;
        }
        m_scratch->frame_done_surfaces.clear();

        int eff_w = 0;
        int eff_h = 0;
        wlr_output_effective_resolution(m_output, &eff_w, &eff_h);
        if (eff_w <= 0 || eff_h <= 0) {
            return;
        }
        const wlr_box out_box{.x = m_x, .y = m_y, .width = eff_w, .height = eff_h};

        auto& entries = m_scratch->frame_done_entries;
        entries.clear();
        collect_frame_done_entries(m_scene.root(), out_box, entries);

        PixmanRegion unoccluded(out_box);

        for (auto it = entries.rbegin(); it != entries.rend(); ++it) {
            if (!unoccluded.not_empty()) {
                break;
            }
            if (it->opaque_rect) {
                PixmanRegion rect_reg(it->vis);
                if (it->round_clip && it->round_clip->radius > 0.0f) {
                    clip_opaque_to_round_clip(rect_reg.get(), *it->round_clip);
                }
                pixman_region32_subtract(unoccluded.get(), unoccluded.get(), rect_reg.get());
                continue;
            }
            const Buffer* b = it->buffer;
            if (!b || !b->surface()) {
                continue;
            }
            if (wlr_surface* surf = primary_surface_for_output(b, m_output);
                surf && box_overlaps_region(unoccluded, it->vis)) {
                wlr_surface_send_frame_done(surf, when);
            }

            if (b->opacity() >= 1.0f) {
                const wlr_surface* s = b->surface();
                if (pixman_region32_not_empty(const_cast<pixman_region32_t*>(&s->opaque_region)) &&
                    s->current.width == b->effective_width() && s->current.height == b->effective_height()) {
                    PixmanRegion op;
                    pixman_region32_copy(op.get(), const_cast<pixman_region32_t*>(&s->opaque_region));
                    pixman_region32_translate(op.get(), it->origin_x, it->origin_y);
                    PixmanRegion clip_r(it->vis);
                    pixman_region32_intersect(op.get(), op.get(), clip_r.get());
                    if (it->round_clip && it->round_clip->radius > 0.0f) {
                        clip_opaque_to_round_clip(op.get(), *it->round_clip);
                    }
                    pixman_region32_subtract(unoccluded.get(), unoccluded.get(), op.get());
                }
            }
        }
        entries.clear();
    }

}
