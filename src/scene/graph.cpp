#include "frost/scene/graph.hpp"
#include "frost/scene.hpp"
#include "frost/util.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace frost::scene {

    namespace {

        void compute_bounds(const Node* node, int origin_x, int origin_y, int& min_x, int& min_y, int& max_x,
                            int& max_y, bool& has_any) noexcept {
            if (!node) {
                return;
            }
            if (node->type() == NodeType::Rect) {
                const auto* r = static_cast<const Rect*>(node);
                if (r->width() > 0 && r->height() > 0) {
                    min_x = std::min(min_x, origin_x);
                    min_y = std::min(min_y, origin_y);
                    max_x = std::max(max_x, origin_x + r->width());
                    max_y = std::max(max_y, origin_y + r->height());
                    has_any = true;
                }
                return;
            }
            if (node->type() == NodeType::Buffer) {
                const auto* b = static_cast<const Buffer*>(node);
                const int w = b->effective_width();
                const int h = b->effective_height();
                if (w > 0 && h > 0) {
                    min_x = std::min(min_x, origin_x);
                    min_y = std::min(min_y, origin_y);
                    max_x = std::max(max_x, origin_x + w);
                    max_y = std::max(max_y, origin_y + h);
                    has_any = true;
                }
                return;
            }
            const auto* t = static_cast<const Tree*>(node);
            for (const Node* child : t->children()) {
                if (!child->enabled()) {
                    continue;
                }
                compute_bounds(child, origin_x + child->x(), origin_y + child->y(), min_x, min_y, max_x, max_y,
                               has_any);
            }
        }

        [[nodiscard]] bool point_in_rounded_box(const wlr_box& box, float radius, float power, double px,
                                                double py) noexcept {
            if (!wlr_box_contains_point(&box, px, py)) {
                return false;
            }
            if (radius <= 0.0f) {
                return true;
            }
            const double hw = static_cast<double>(box.width) * 0.5;
            const double hh = static_cast<double>(box.height) * 0.5;
            const double r = std::min({static_cast<double>(radius), hw, hh});
            const double cx = static_cast<double>(box.x) + hw;
            const double cy = static_cast<double>(box.y) + hh;
            const double dx = std::max(0.0, std::abs(px - cx) - (hw - r));
            const double dy = std::max(0.0, std::abs(py - cy) - (hh - r));
            if (dx <= 0.0 || dy <= 0.0) {
                return true;
            }
            if (std::abs(power - 2.0f) < 1e-3f) {
                return ((dx * dx) + (dy * dy)) <= (r * r);
            }
            const double p = static_cast<double>(std::clamp(power, 1.0f, 10.0f));
            return (std::pow(dx / r, p) + std::pow(dy / r, p)) <= 1.0;
        }

        [[nodiscard]] bool round_clips_equal(const RoundClip& a, const RoundClip& b) noexcept {
            return wlr_box_equal(&a.box, &b.box) && std::abs(a.radius - b.radius) < 1e-3f &&
                   std::abs(a.power - b.power) < 1e-3f && a.border_overlap == b.border_overlap;
        }

    }

    Node::Node(NodeType type, Scene* scene, Tree* parent) noexcept : m_type(type), m_scene(scene), m_parent(parent) {
        wl_signal_init(&m_destroy_signal);
        if (m_parent) {
            m_parent->m_children.push_back(this);
        }
    }

    Node::~Node() {
        emit_destroy();
    }

    void Node::emit_destroy() noexcept {
        if (m_destroy_emitted) {
            return;
        }
        m_destroy_emitted = true;
        detach_from_parent();
        wl_signal_emit_mutable(&m_destroy_signal, nullptr);
    }

    void Node::detach_from_parent() noexcept {
        if (m_parent) {
            std::erase(m_parent->m_children, this);
            m_parent = nullptr;
        }
    }

    void Node::propagate_scene(Scene* scene) noexcept {
        m_scene = scene;
        if (m_type == NodeType::Tree) {
            for (Node* child : static_cast<Tree*>(this)->m_children) {
                child->propagate_scene(scene);
            }
        }
    }

    void Node::destroy() noexcept {
        delete this;
    }

    bool Node::coords(int& lx, int& ly) const noexcept {
        int x = 0;
        int y = 0;
        bool visible = true;
        const Node* cur = this;
        while (cur) {
            if (!cur->m_enabled) {
                visible = false;
            }
            x += cur->m_x;
            y += cur->m_y;
            cur = cur->m_parent;
        }
        lx = x;
        ly = y;
        return visible;
    }

    void Node::damage() const noexcept {
        if (!m_scene) {
            return;
        }
        int ox = 0;
        int oy = 0;
        if (!coords(ox, oy)) {
            return;
        }

        if (m_type == NodeType::Rect) {
            const auto* r = static_cast<const Rect*>(this);
            if (r->width() <= 0 || r->height() <= 0) {
                return;
            }
            wlr_box outer{.x = ox, .y = oy, .width = r->width(), .height = r->height()};
            if (r->clip()) {
                wlr_box c = *r->clip();
                c.x += ox;
                c.y += oy;
                if (!wlr_box_intersection(&outer, &outer, &c)) {
                    return;
                }
            }
            const int bw = r->border_width();
            if (bw > 0) {
                const int inner_w = r->width() - (2 * bw);
                const int inner_h = r->height() - (2 * bw);
                const int edge =
                    bw + ((r->corner_radius() > 0.0f) ? (static_cast<int>(std::ceil(r->corner_radius())) + 1) : 0);
                if (inner_w > 2 && inner_h > 2 && (2 * edge) < r->width() && (2 * edge) < r->height()) {
                    const auto damage_part = [&](const wlr_box& part) noexcept {
                        wlr_box clipped{};
                        if (wlr_box_intersection(&clipped, &part, &outer)) {
                            m_scene->damage_box(clipped);
                        }
                    };
                    const int mid_y = oy + bw;
                    damage_part({.x = ox, .y = oy, .width = r->width(), .height = bw});
                    damage_part({.x = ox, .y = oy + r->height() - bw, .width = r->width(), .height = bw});
                    damage_part({.x = ox, .y = mid_y, .width = bw, .height = inner_h});
                    damage_part({.x = ox + r->width() - bw, .y = mid_y, .width = bw, .height = inner_h});
                    if (edge > bw) {
                        const int csize = edge - bw;
                        damage_part({.x = ox + bw, .y = mid_y, .width = csize, .height = csize});
                        damage_part({.x = ox + r->width() - edge, .y = mid_y, .width = csize, .height = csize});
                        damage_part({.x = ox + bw, .y = oy + r->height() - edge, .width = csize, .height = csize});
                        damage_part({
                            .x = ox + r->width() - edge,
                            .y = oy + r->height() - edge,
                            .width = csize,
                            .height = csize,
                        });
                    }
                    return;
                }
            }
            m_scene->damage_box(outer);
            return;
        }

        int min_x = std::numeric_limits<int>::max();
        int min_y = std::numeric_limits<int>::max();
        int max_x = std::numeric_limits<int>::min();
        int max_y = std::numeric_limits<int>::min();
        bool has_any = false;
        compute_bounds(this, ox, oy, min_x, min_y, max_x, max_y, has_any);
        if (has_any && max_x > min_x && max_y > min_y) {
            m_scene->damage_box({.x = min_x, .y = min_y, .width = max_x - min_x, .height = max_y - min_y});
        }
    }

    void Node::set_position(int x, int y) noexcept {
        if (m_x == x && m_y == y) {
            return;
        }
        if (m_enabled) {
            damage();
        }
        m_x = x;
        m_y = y;
        if (m_enabled) {
            damage();
        }
    }

    void Node::set_enabled(bool enabled) noexcept {
        if (m_enabled == enabled) {
            return;
        }
        if (m_enabled) {
            damage();
        }
        m_enabled = enabled;
        if (m_enabled) {
            damage();
        }
    }

    void Node::reparent(Tree* new_parent) noexcept {
        if (!new_parent || new_parent == m_parent || new_parent == this) {
            return;
        }
        for (const Tree* ancestor = new_parent; ancestor; ancestor = ancestor->m_parent) {
            if (ancestor == this) {
                return;
            }
        }
        if (m_enabled) {
            damage();
        }
        detach_from_parent();
        m_parent = new_parent;
        if (m_scene != new_parent->m_scene) {
            propagate_scene(new_parent->m_scene);
        }
        m_parent->m_children.push_back(this);
        if (m_enabled) {
            damage();
        }
    }

    void Node::raise_to_top() noexcept {
        if (!m_parent) {
            return;
        }
        auto& siblings = m_parent->m_children;
        auto it = std::ranges::find(siblings, this);
        if (it == siblings.end() || std::next(it) == siblings.end()) {
            return;
        }
        std::rotate(it, std::next(it), siblings.end());
        if (m_enabled) {
            damage();
        }
    }

    void Node::place_below(Node* sibling) noexcept {
        if (!m_parent || !sibling || sibling == this || sibling->m_parent != m_parent) {
            return;
        }
        auto& siblings = m_parent->m_children;
        auto cur_it = std::ranges::find(siblings, this);
        if (cur_it == siblings.end()) {
            return;
        }
        if (std::next(cur_it) != siblings.end() && *std::next(cur_it) == sibling) {
            return;
        }
        siblings.erase(cur_it);
        auto sib_it = std::ranges::find(siblings, sibling);
        siblings.insert(sib_it, this);
        if (m_enabled) {
            damage();
        }
    }

    Tree::Tree(Scene* scene, Tree* parent) noexcept : Node(NodeType::Tree, scene, parent) {}

    Tree::~Tree() {
        if (m_enabled) {
            damage();
        }
        m_enabled = false;
        emit_destroy();
        m_attachment.reset();
        destroy_children();
    }

    void Tree::destroy_children() noexcept {
        while (!m_children.empty()) {
            Node* child = m_children.back();
            delete child;
        }
    }

    void Tree::set_clip(const std::optional<wlr_box>& clip) noexcept {
        if (m_clip.has_value() == clip.has_value() && (!m_clip || wlr_box_equal(&*m_clip, &*clip))) {
            return;
        }
        m_clip = clip;
        if (m_enabled) {
            damage();
        }
    }

    void Tree::set_round_clip(const std::optional<RoundClip>& clip) noexcept {
        std::optional<RoundClip> normalized;
        if (clip && clip->radius > 0.0f && clip->box.width > 0 && clip->box.height > 0) {
            normalized = *clip;
            normalized->power = std::clamp(normalized->power, 1.0f, 10.0f);
        }
        if (m_round_clip.has_value() == normalized.has_value() &&
            (!m_round_clip || round_clips_equal(*m_round_clip, *normalized))) {
            return;
        }
        m_round_clip = normalized;
        if (m_enabled) {
            damage();
        }
    }

    void Tree::set_attachment(std::unique_ptr<TreeAttachment> attachment) noexcept {
        m_attachment = std::move(attachment);
    }

    Tree* Tree::create_tree() {
        return new Tree(m_scene, this);
    }

    Rect* Tree::create_rect(int w, int h, const std::array<float, 4>& color) {
        return new Rect(m_scene, this, w, h, color);
    }

    Buffer* Tree::create_buffer(wlr_buffer* buffer) {
        return new Buffer(m_scene, this, buffer);
    }

    Node* Tree::node_at(double lx, double ly, double* sx, double* sy, bool ignore_untagged_rects) const {
        int ox = 0;
        int oy = 0;
        if (!coords(ox, oy)) {
            return nullptr;
        }
        std::optional<wlr_box> inherited_clip;
        for (const Tree* p = m_parent; p; p = p->parent()) {
            int px = 0;
            int py = 0;
            if ((p->clip() || p->round_clip()) && p->coords(px, py)) {
                if (p->clip() && !intersect_clip_box(inherited_clip, *p->clip(), px, py, inherited_clip)) {
                    return nullptr;
                }
                if (p->round_clip() && p->round_clip()->radius > 0.0f) {
                    wlr_box rbox = p->round_clip()->box;
                    rbox.x += px;
                    rbox.y += py;
                    if (!point_in_rounded_box(rbox, p->round_clip()->radius, p->round_clip()->power, lx, ly)) {
                        return nullptr;
                    }
                }
            }
        }
        return node_at_impl(ox, oy, inherited_clip, lx, ly, sx, sy, ignore_untagged_rects);
    }

    Node* Tree::node_at_impl(int origin_x, int origin_y, const std::optional<wlr_box>& clip_box, double lx, double ly,
                             double* sx, double* sy, bool ignore_untagged_rects) const {
        std::optional<wlr_box> eff_clip = clip_box;
        if (m_clip && !intersect_clip_box(eff_clip, *m_clip, origin_x, origin_y, eff_clip)) {
            return nullptr;
        }

        if (eff_clip && !wlr_box_contains_point(&*eff_clip, lx, ly)) {
            return nullptr;
        }

        if (m_round_clip && m_round_clip->radius > 0.0f) {
            wlr_box rbox = m_round_clip->box;
            rbox.x += origin_x;
            rbox.y += origin_y;
            if (!point_in_rounded_box(rbox, m_round_clip->radius, m_round_clip->power, lx, ly)) {
                return nullptr;
            }
        }

        for (auto it = m_children.rbegin(); it != m_children.rend(); ++it) {
            Node* child = *it;
            if (!child->enabled()) {
                continue;
            }
            const int cx = origin_x + child->x();
            const int cy = origin_y + child->y();
            if (child->type() == NodeType::Tree) {
                if (Node* hit = static_cast<const Tree*>(child)->node_at_impl(cx, cy, eff_clip, lx, ly, sx, sy,
                                                                              ignore_untagged_rects)) {
                    return hit;
                }
            } else if (child->type() == NodeType::Rect) {
                if (ignore_untagged_rects && (!child->parent() || !child->parent()->data)) {
                    continue;
                }
                const auto* r = static_cast<const Rect*>(child);
                const wlr_box box{.x = cx, .y = cy, .width = r->width(), .height = r->height()};
                if (!wlr_box_contains_point(&box, lx, ly)) {
                    continue;
                }
                if (r->clip()) {
                    wlr_box c = *r->clip();
                    c.x += cx;
                    c.y += cy;
                    if (!wlr_box_contains_point(&c, lx, ly)) {
                        continue;
                    }
                }
                if (const int bw = r->border_width(); bw > 0) {
                    const float in_r = r->corner_radius();
                    const float power = r->corner_power();
                    const float out_r = (in_r > 0.0f) ? (in_r + static_cast<float>(bw)) : 0.0f;
                    if (!point_in_rounded_box(box, out_r, power, lx, ly)) {
                        continue;
                    }
                    const wlr_box inner{
                        .x = cx + bw,
                        .y = cy + bw,
                        .width = std::max(0, r->width() - (2 * bw)),
                        .height = std::max(0, r->height() - (2 * bw)),
                    };
                    if (inner.width > 0 && inner.height > 0 && point_in_rounded_box(inner, in_r, power, lx, ly)) {
                        continue;
                    }
                }
                if (sx) {
                    *sx = lx - cx;
                }
                if (sy) {
                    *sy = ly - cy;
                }
                return child;
            } else if (child->type() == NodeType::Buffer) {
                const auto* b = static_cast<const Buffer*>(child);
                if (!b->accepts_input() || !b->raw_buffer() || b->opacity() <= 0.0f) {
                    continue;
                }
                const int w = b->effective_width();
                const int h = b->effective_height();
                const wlr_box box{.x = cx, .y = cy, .width = w, .height = h};
                if (!wlr_box_contains_point(&box, lx, ly)) {
                    continue;
                }
                const double local_x = lx - cx;
                const double local_y = ly - cy;
                if (wlr_surface* surf = b->surface()) {
                    const double surf_x =
                        (surf->current.width > 0 && w > 0) ? (local_x * surf->current.width / w) : local_x;
                    const double surf_y =
                        (surf->current.height > 0 && h > 0) ? (local_y * surf->current.height / h) : local_y;
                    if (!wlr_surface_point_accepts_input(surf, surf_x, surf_y)) {
                        continue;
                    }
                    if (sx) {
                        *sx = surf_x;
                    }
                    if (sy) {
                        *sy = surf_y;
                    }
                    return child;
                }
                if (sx) {
                    *sx = local_x;
                }
                if (sy) {
                    *sy = local_y;
                }
                return child;
            }
        }
        return nullptr;
    }

    Rect::Rect(Scene* scene, Tree* parent, int w, int h, const std::array<float, 4>& color) noexcept
        : Node(NodeType::Rect, scene, parent), m_width(w), m_height(h), m_color(color) {
        if (m_width > 0 && m_height > 0) {
            damage();
        }
    }

    Rect::~Rect() {
        if (m_enabled) {
            damage();
        }
        emit_destroy();
    }

    void Rect::set_size(int w, int h) noexcept {
        if (m_width == w && m_height == h) {
            return;
        }
        if (m_enabled) {
            damage();
        }
        m_width = w;
        m_height = h;
        if (m_enabled) {
            damage();
        }
    }

    void Rect::set_color(const std::array<float, 4>& color) noexcept {
        if (m_color == color) {
            return;
        }
        m_color = color;
        if (m_enabled) {
            damage();
        }
    }

    void Rect::set_border(int border_width, float inner_radius, float power) noexcept {
        const int bw = std::max(0, border_width);
        const float r = std::max(0.0f, inner_radius);
        const float p = std::clamp(power, 1.0f, 10.0f);
        if (m_border_width == bw && std::abs(m_corner_radius - r) < 1e-3f && std::abs(m_corner_power - p) < 1e-3f) {
            return;
        }
        if (m_enabled) {
            damage();
        }
        m_border_width = bw;
        m_corner_radius = r;
        m_corner_power = p;
        if (m_enabled) {
            damage();
        }
    }

    void Rect::set_clip(const std::optional<wlr_box>& clip) noexcept {
        if (m_clip.has_value() == clip.has_value() && (!m_clip || wlr_box_equal(&*m_clip, &*clip))) {
            return;
        }
        if (m_enabled) {
            damage();
        }
        m_clip = clip;
        if (m_enabled) {
            damage();
        }
    }

    Buffer::Buffer(Scene* scene, Tree* parent, wlr_buffer* buffer) noexcept : Node(NodeType::Buffer, scene, parent) {
        if (buffer) {
            m_buffer = wlr_buffer_lock(buffer);
            damage();
        }
    }

    Buffer::~Buffer() {
        if (m_enabled) {
            damage();
        }
        emit_destroy();
        clear_surface(true);
        release_texture();
        if (m_buffer) {
            wlr_buffer_unlock(m_buffer);
            m_buffer = nullptr;
        }
    }

    void Buffer::clear_surface(bool send_leave) noexcept {
        if (send_leave && m_surface) {
            for (const auto& entry : m_entered_outputs) {
                wlr_surface_send_leave(m_surface, entry.output);
            }
        }
        m_entered_outputs.clear();
        m_primary_output = nullptr;
        m_surface = nullptr;
    }

    void Buffer::release_texture() noexcept {
        if (m_texture) {
            wlr_texture_destroy(m_texture);
            m_texture = nullptr;
        }
    }

    void Buffer::set_buffer(wlr_buffer* buffer, const pixman_region32_t* damage_region) noexcept {
        const int old_w = effective_width();
        const int old_h = effective_height();
        const bool buffer_changed = (m_buffer != buffer);

        if (!buffer || wlr_client_buffer_get(buffer)) {
            release_texture();
        } else if (m_texture &&
                   !wlr_texture_update_from_buffer(m_texture, buffer, buffer_changed ? nullptr : damage_region)) {
            release_texture();
        }

        wlr_buffer* prev = m_buffer;
        m_buffer = buffer ? wlr_buffer_lock(buffer) : nullptr;
        if (prev) {
            wlr_buffer_unlock(prev);
        }

        const int new_w = effective_width();
        const int new_h = effective_height();
        if (!m_enabled) {
            return;
        }

        const bool size_changed = (old_w != new_w || old_h != new_h);
        if (!buffer || !prev || size_changed) {
            if (old_w > 0 && old_h > 0 && m_scene) {
                int lx = 0;
                int ly = 0;
                if (coords(lx, ly)) {
                    m_scene->damage_box({.x = lx, .y = ly, .width = old_w, .height = old_h});
                }
            }
            if (buffer) {
                damage();
            }
            return;
        }

        if (damage_region && m_scene) {
            int lx = 0;
            int ly = 0;
            if (coords(lx, ly)) {
                int nrects = 0;
                const pixman_box32_t* rects =
                    pixman_region32_rectangles(const_cast<pixman_region32_t*>(damage_region), &nrects);
                if (nrects == 0) {
                    if (buffer_changed) {
                        damage();
                    }
                    return;
                }
                double sx = 1.0;
                double sy = 1.0;
                if (m_surface && m_surface->current.width > 0 && m_surface->current.height > 0 && new_w > 0 &&
                    new_h > 0) {
                    sx = static_cast<double>(new_w) / m_surface->current.width;
                    sy = static_cast<double>(new_h) / m_surface->current.height;
                }
                for (int i = 0; i < nrects; ++i) {
                    const int x1 = static_cast<int>(std::floor(rects[i].x1 * sx));
                    const int y1 = static_cast<int>(std::floor(rects[i].y1 * sy));
                    const int x2 = static_cast<int>(std::ceil(rects[i].x2 * sx));
                    const int y2 = static_cast<int>(std::ceil(rects[i].y2 * sy));
                    if (x2 > x1 && y2 > y1) {
                        m_scene->damage_box({.x = lx + x1, .y = ly + y1, .width = x2 - x1, .height = y2 - y1});
                    }
                }
                return;
            }
        }
        damage();
    }

    void Buffer::set_source_box(const wlr_fbox& box) noexcept {
        if (m_src_box.x == box.x && m_src_box.y == box.y && m_src_box.width == box.width &&
            m_src_box.height == box.height) {
            return;
        }
        m_src_box = box;
        if (m_enabled) {
            damage();
        }
    }

    void Buffer::set_dest_size(int w, int h) noexcept {
        if (m_dst_width == w && m_dst_height == h) {
            return;
        }
        if (m_enabled) {
            damage();
        }
        m_dst_width = w;
        m_dst_height = h;
        if (m_enabled) {
            damage();
        }
    }

    void Buffer::set_transform(wl_output_transform tr) noexcept {
        if (m_transform == tr) {
            return;
        }
        if (m_enabled) {
            damage();
        }
        m_transform = tr;
        if (m_enabled) {
            damage();
        }
    }

    void Buffer::set_filter_mode(wlr_scale_filter_mode mode) noexcept {
        if (m_filter_mode == mode) {
            return;
        }
        m_filter_mode = mode;
        if (m_enabled) {
            damage();
        }
    }

    void Buffer::set_opacity(float opacity) noexcept {
        if (m_opacity == opacity) {
            return;
        }
        m_opacity = opacity;
        if (m_enabled) {
            damage();
        }
    }

    void Buffer::set_color_encoding(wlr_color_encoding enc) noexcept {
        if (m_color_encoding == enc) {
            return;
        }
        m_color_encoding = enc;
        if (m_enabled) {
            damage();
        }
    }

    void Buffer::set_color_range(wlr_color_range range) noexcept {
        if (m_color_range == range) {
            return;
        }
        m_color_range = range;
        if (m_enabled) {
            damage();
        }
    }

    void Buffer::set_transfer_function(wlr_color_transfer_function tf) noexcept {
        if (m_transfer_function == tf) {
            return;
        }
        m_transfer_function = tf;
        if (m_enabled) {
            damage();
        }
    }

    void Buffer::set_primaries(std::optional<wlr_color_primaries> primaries) noexcept {
        if (m_primaries.has_value() == primaries.has_value() &&
            (!m_primaries || primaries_equal(*m_primaries, *primaries))) {
            return;
        }
        m_primaries = primaries;
        if (m_enabled) {
            damage();
        }
    }

    Buffer* Buffer::clone_into(Tree* parent) const {
        if (!parent || !m_buffer) {
            return nullptr;
        }
        Buffer* clone = parent->create_buffer(m_buffer);
        if (!clone) {
            return nullptr;
        }
        clone->set_source_box(m_src_box);
        clone->set_dest_size(m_dst_width, m_dst_height);
        clone->set_transform(m_transform);
        clone->set_filter_mode(m_filter_mode);
        clone->set_opacity(m_opacity);
        clone->set_color_encoding(m_color_encoding);
        clone->set_color_range(m_color_range);
        clone->set_transfer_function(m_transfer_function);
        clone->set_primaries(m_primaries);
        clone->set_accepts_input(m_accepts_input);
        return clone;
    }

    wlr_texture* Buffer::acquire_texture(wlr_renderer* renderer) noexcept {
        if (!m_buffer || !renderer) {
            return nullptr;
        }
        if (auto* client_buf = wlr_client_buffer_get(m_buffer)) {
            return client_buf->texture;
        }
        if (!m_texture) {
            m_texture = wlr_texture_from_buffer(renderer, m_buffer);
        }
        return m_texture;
    }

    void Buffer::sync_output_enter(wlr_output* output, bool visible, int overlap_area) noexcept {
        if (!output) {
            return;
        }
        auto it =
            std::ranges::find_if(m_entered_outputs, [output](const EnteredOutput& e) { return e.output == output; });
        if (visible) {
            if (it == m_entered_outputs.end()) {
                m_entered_outputs.push_back({.output = output, .overlap_area = overlap_area});
                if (m_surface) {
                    wlr_surface_send_enter(m_surface, output);
                }
            } else {
                it->overlap_area = overlap_area;
            }
        } else if (it != m_entered_outputs.end()) {
            m_entered_outputs.erase(it);
            if (m_surface) {
                wlr_surface_send_leave(m_surface, output);
            }
        }

        wlr_output* prev_primary = m_primary_output;
        m_primary_output = nullptr;
        if (m_entered_outputs.empty()) {
            return;
        }

        float max_scale = m_entered_outputs.front().output->scale;
        int best_area = -1;
        for (const auto& entry : m_entered_outputs) {
            max_scale = std::max(max_scale, entry.output->scale);
            if (entry.overlap_area > best_area) {
                best_area = entry.overlap_area;
                m_primary_output = entry.output;
            }
        }

        if (!m_surface || !m_primary_output) {
            return;
        }

        wlr_fractional_scale_v1_notify_scale(m_surface, max_scale);
        wlr_surface_set_preferred_buffer_scale(m_surface, std::max(1, static_cast<int32_t>(std::ceil(max_scale))));
        wlr_surface_set_preferred_buffer_transform(m_surface, m_primary_output->transform);

        if (m_primary_output != prev_primary && m_scene && m_scene->color_manager() &&
            m_primary_output->image_description) {
            const auto* desc = m_primary_output->image_description;
            wlr_image_description_v1_data data{};
            data.tf_named = wlr_color_manager_v1_transfer_function_from_wlr(desc->transfer_function);
            data.primaries_named = wlr_color_manager_v1_primaries_from_wlr(desc->primaries);
            wlr_color_manager_v1_set_surface_preferred_image_description(m_scene->color_manager(), m_surface, &data);
        }
    }

}
