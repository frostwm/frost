#include "frost/scene/graph.hpp"
#include "frost/scene.hpp"
#include "frost/util.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace frost::scene {

    namespace {

        [[nodiscard]] bool clipped_node_box(int ox, int oy, int w, int h, const std::optional<wlr_box>& clip,
                                            wlr_box& out) noexcept {
            if (w <= 0 || h <= 0) {
                return false;
            }
            out = {.x = ox, .y = oy, .width = w, .height = h};
            if (clip) {
                wlr_box c = *clip;
                c.x += ox;
                c.y += oy;
                if (!wlr_box_intersection(&out, &out, &c)) {
                    return false;
                }
            }
            return true;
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

        void bump_scene_generation(Scene* scene) noexcept {
            if (scene) {
                scene->bump_generation();
            }
        }

    }

    void Node::Bounds::include(int x, int y, int w, int h) noexcept {
        if (w <= 0 || h <= 0) {
            return;
        }
        if (!has_any) {
            min_x = x;
            min_y = y;
            max_x = x + w;
            max_y = y + h;
            has_any = true;
            return;
        }
        min_x = std::min(min_x, x);
        min_y = std::min(min_y, y);
        max_x = std::max(max_x, x + w);
        max_y = std::max(max_y, y + h);
    }

    Node::Node(NodeType type, Scene* scene, Tree* parent) noexcept : m_type(type), m_scene(scene), m_parent(parent) {
        wl_signal_init(&m_destroy_signal);
        if (m_parent) {
            m_parent->m_children.push_back(this);
        }
        bump_scene_generation(m_scene);
    }

    Node::~Node() {
        emit_destroy();
    }

    void Node::emit_destroy() noexcept {
        if (m_destroy_emitted) {
            return;
        }
        m_destroy_emitted = true;
        bump_scene_generation(m_scene);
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
        damage_at(ox, oy);
    }

    void Node::damage_at(int ox, int oy) const noexcept {
        Bounds bounds{};
        expand_bounds(ox, oy, bounds);
        if (bounds.has_any && bounds.max_x > bounds.min_x && bounds.max_y > bounds.min_y) {
            m_scene->damage_box({
                .x = bounds.min_x,
                .y = bounds.min_y,
                .width = bounds.max_x - bounds.min_x,
                .height = bounds.max_y - bounds.min_y,
            });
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
        bump_scene_generation(m_scene);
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
        bump_scene_generation(m_scene);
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
        Scene* prev_scene = m_scene;
        detach_from_parent();
        m_parent = new_parent;
        if (m_scene != new_parent->m_scene) {
            propagate_scene(new_parent->m_scene);
        }
        m_parent->m_children.push_back(this);
        bump_scene_generation(prev_scene);
        if (m_scene != prev_scene) {
            bump_scene_generation(m_scene);
        }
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
        bump_scene_generation(m_scene);
        if (m_enabled) {
            damage();
        }
    }

    void Node::lower_to_bottom() noexcept {
        if (!m_parent) {
            return;
        }
        auto& siblings = m_parent->m_children;
        auto it = std::ranges::find(siblings, this);
        if (it == siblings.end() || it == siblings.begin()) {
            return;
        }
        std::rotate(siblings.begin(), it, std::next(it));
        bump_scene_generation(m_scene);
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
        bump_scene_generation(m_scene);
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
        bump_scene_generation(m_scene);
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
        bump_scene_generation(m_scene);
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

    Border* Tree::create_border() {
        return new Border(m_scene, this);
    }

    Shadow* Tree::create_shadow() {
        return new Shadow(m_scene, this);
    }

    Buffer* Tree::create_buffer(wlr_buffer* buffer) {
        return new Buffer(m_scene, this, buffer);
    }

    void Tree::propagate_scene(Scene* scene) noexcept {
        Node::propagate_scene(scene);
        for (Node* child : m_children) {
            child->propagate_scene(scene);
        }
    }

    void Tree::expand_bounds(int origin_x, int origin_y, Bounds& bounds) const noexcept {
        for (const Node* child : m_children) {
            if (!child->enabled()) {
                continue;
            }
            child->expand_bounds(origin_x + child->x(), origin_y + child->y(), bounds);
        }
    }

    Node* Tree::node_at(double lx, double ly, double* sx, double* sy) const {
        if (!m_accepts_input) {
            return nullptr;
        }
        int ox = 0;
        int oy = 0;
        if (!coords(ox, oy)) {
            return nullptr;
        }
        std::optional<wlr_box> inherited_clip;
        for (const Tree* p = m_parent; p; p = p->parent()) {
            if (!p->accepts_input()) {
                return nullptr;
            }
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
        return hit_test(ox, oy, inherited_clip, lx, ly, sx, sy);
    }

    Node* Tree::hit_test(int origin_x, int origin_y, const std::optional<wlr_box>& clip_box, double lx, double ly,
                         double* sx, double* sy) const noexcept {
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
            if (!child->enabled() || !child->accepts_input()) {
                continue;
            }
            const int cx = origin_x + child->x();
            const int cy = origin_y + child->y();
            if (Node* hit = child->hit_test(cx, cy, eff_clip, lx, ly, sx, sy)) {
                return hit;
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

    void Rect::damage_at(int ox, int oy) const noexcept {
        wlr_box outer{};
        if (clipped_node_box(ox, oy, m_width, m_height, m_clip, outer)) {
            m_scene->damage_box(outer);
        }
    }

    void Rect::expand_bounds(int origin_x, int origin_y, Bounds& bounds) const noexcept {
        bounds.include(origin_x, origin_y, m_width, m_height);
    }

    Node* Rect::hit_test(int origin_x, int origin_y, const std::optional<wlr_box>& /*clip_box*/, double lx, double ly,
                         double* sx, double* sy) const noexcept {
        wlr_box hit_box{};
        if (!clipped_node_box(origin_x, origin_y, m_width, m_height, m_clip, hit_box) ||
            !wlr_box_contains_point(&hit_box, lx, ly)) {
            return nullptr;
        }
        if (sx) {
            *sx = lx - origin_x;
        }
        if (sy) {
            *sy = ly - origin_y;
        }
        return const_cast<Rect*>(this);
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
        bump_scene_generation(m_scene);
        if (m_enabled) {
            damage();
        }
    }

    void Rect::set_color(const std::array<float, 4>& color) noexcept {
        if (m_color == color) {
            return;
        }
        m_color = color;
        bump_scene_generation(m_scene);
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
        bump_scene_generation(m_scene);
        if (m_enabled) {
            damage();
        }
    }

    Border::Border(Scene* scene, Tree* parent) noexcept : Node(NodeType::Border, scene, parent) {}

    Border::~Border() {
        if (m_enabled) {
            damage();
        }
        emit_destroy();
    }

    void Border::damage_at(int ox, int oy) const noexcept {
        if (m_border_width <= 0) {
            return;
        }
        wlr_box outer{};
        if (!clipped_node_box(ox, oy, m_width, m_height, m_clip, outer)) {
            return;
        }
        const int bw = m_border_width;
        const int inner_w = m_width - (2 * bw);
        const int inner_h = m_height - (2 * bw);
        const int edge = bw + ((m_corner_radius > 0.0f) ? (static_cast<int>(std::ceil(m_corner_radius)) + 1) : 0);
        if (inner_w > 2 && inner_h > 2 && (2 * edge) < m_width && (2 * edge) < m_height) {
            const auto damage_part = [&](const wlr_box& part) noexcept {
                wlr_box clipped{};
                if (wlr_box_intersection(&clipped, &part, &outer)) {
                    m_scene->damage_box(clipped);
                }
            };
            const int mid_y = oy + bw;
            damage_part({.x = ox, .y = oy, .width = m_width, .height = bw});
            damage_part({.x = ox, .y = oy + m_height - bw, .width = m_width, .height = bw});
            damage_part({.x = ox, .y = mid_y, .width = bw, .height = inner_h});
            damage_part({.x = ox + m_width - bw, .y = mid_y, .width = bw, .height = inner_h});
            if (edge > bw) {
                const int csize = edge - bw;
                damage_part({.x = ox + bw, .y = mid_y, .width = csize, .height = csize});
                damage_part({.x = ox + m_width - edge, .y = mid_y, .width = csize, .height = csize});
                damage_part({.x = ox + bw, .y = oy + m_height - edge, .width = csize, .height = csize});
                damage_part({
                    .x = ox + m_width - edge,
                    .y = oy + m_height - edge,
                    .width = csize,
                    .height = csize,
                });
            }
            return;
        }
        m_scene->damage_box(outer);
    }

    void Border::expand_bounds(int origin_x, int origin_y, Bounds& bounds) const noexcept {
        if (m_border_width > 0) {
            bounds.include(origin_x, origin_y, m_width, m_height);
        }
    }

    Node* Border::hit_test(int origin_x, int origin_y, const std::optional<wlr_box>& /*clip_box*/, double lx, double ly,
                           double* sx, double* sy) const noexcept {
        if (m_border_width <= 0) {
            return nullptr;
        }
        wlr_box hit_box{};
        if (!clipped_node_box(origin_x, origin_y, m_width, m_height, m_clip, hit_box) ||
            !wlr_box_contains_point(&hit_box, lx, ly)) {
            return nullptr;
        }
        const wlr_box box{.x = origin_x, .y = origin_y, .width = m_width, .height = m_height};
        const float out_r = (m_corner_radius > 0.0f) ? (m_corner_radius + static_cast<float>(m_border_width)) : 0.0f;
        if (!point_in_rounded_box(box, out_r, m_corner_power, lx, ly)) {
            return nullptr;
        }
        const wlr_box inner{
            .x = origin_x + m_border_width,
            .y = origin_y + m_border_width,
            .width = std::max(0, m_width - (2 * m_border_width)),
            .height = std::max(0, m_height - (2 * m_border_width)),
        };
        if (inner.width > 0 && inner.height > 0 &&
            point_in_rounded_box(inner, m_corner_radius, m_corner_power, lx, ly)) {
            return nullptr;
        }
        if (sx) {
            *sx = lx - origin_x;
        }
        if (sy) {
            *sy = ly - origin_y;
        }
        return const_cast<Border*>(this);
    }

    void Border::set_size(int w, int h) noexcept {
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

    void Border::set_color(const std::array<float, 4>& color) noexcept {
        if (m_color == color) {
            return;
        }
        m_color = color;
        if (m_enabled) {
            damage();
        }
    }

    void Border::set_border(int border_width, float inner_radius, float power) noexcept {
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

    void Border::set_clip(const std::optional<wlr_box>& clip) noexcept {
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

    void subtract_rounded_corners(pixman_region32_t* region, const wlr_box& box, float radius) noexcept {
        if (radius <= 0.0f || box.width <= 0 || box.height <= 0) {
            return;
        }
        const int r = std::min({static_cast<int>(std::ceil(radius)) + 1, box.width, box.height});
        if (r <= 0) {
            return;
        }
        const auto ur = static_cast<unsigned>(r);
        PixmanRegion corners;
        pixman_region32_union_rect(corners.get(), corners.get(), box.x, box.y, ur, ur);
        pixman_region32_union_rect(corners.get(), corners.get(), box.x + box.width - r, box.y, ur, ur);
        pixman_region32_union_rect(corners.get(), corners.get(), box.x, box.y + box.height - r, ur, ur);
        pixman_region32_union_rect(corners.get(), corners.get(), box.x + box.width - r, box.y + box.height - r, ur, ur);
        pixman_region32_subtract(region, region, corners.get());
    }

    void subtract_hollow_cutout(pixman_region32_t* region, const wlr_box& cutout, float radius) noexcept {
        if (cutout.width <= 2 || cutout.height <= 2) {
            return;
        }
        PixmanRegion hollow(cutout.x + 1, cutout.y + 1, cutout.width - 2, cutout.height - 2);
        if (radius > 0.0f) {
            subtract_rounded_corners(hollow.get(), cutout, radius);
        }
        pixman_region32_subtract(region, region, hollow.get());
    }

    Shadow::Shadow(Scene* scene, Tree* parent) noexcept : Node(NodeType::Shadow, scene, parent) {
        m_accepts_input = false;
    }

    Shadow::~Shadow() {
        if (m_enabled) {
            damage();
        }
        emit_destroy();
    }

    void Shadow::damage_at(int ox, int oy) const noexcept {
        if (!is_visible_geometry()) {
            return;
        }
        wlr_box outer{};
        if (!clipped_node_box(ox, oy, m_width, m_height, m_clip, outer)) {
            return;
        }
        PixmanRegion reg(outer);
        const wlr_box cut_world{
            .x = ox + m_cutout_box.x,
            .y = oy + m_cutout_box.y,
            .width = m_cutout_box.width,
            .height = m_cutout_box.height,
        };
        subtract_hollow_cutout(reg.get(), cut_world, m_cutout_radius);
        int nrects = 0;
        const pixman_box32_t* rects = pixman_region32_rectangles(reg.get(), &nrects);
        for (int i = 0; i < nrects; ++i) {
            const int w = rects[i].x2 - rects[i].x1;
            const int h = rects[i].y2 - rects[i].y1;
            if (w > 0 && h > 0) {
                m_scene->damage_box({.x = rects[i].x1, .y = rects[i].y1, .width = w, .height = h});
            }
        }
    }

    void Shadow::expand_bounds(int origin_x, int origin_y, Bounds& bounds) const noexcept {
        if (is_visible_geometry()) {
            bounds.include(origin_x, origin_y, m_width, m_height);
        }
    }

    Node* Shadow::hit_test(int /*origin_x*/, int /*origin_y*/, const std::optional<wlr_box>& /*clip_box*/,
                           double /*lx*/, double /*ly*/, double* /*sx*/, double* /*sy*/) const noexcept {
        return nullptr;
    }

    void Shadow::configure(const Config& cfg) noexcept {
        const float cr = std::max(0.0f, cfg.caster_radius);
        const float kr = std::max(0.0f, cfg.cutout_radius);
        const float p = std::clamp(cfg.corner_power, 1.0f, 10.0f);
        const float s = std::max(0.0f, cfg.softness);

        const bool clip_same =
            m_clip.has_value() == cfg.clip.has_value() && (!m_clip || wlr_box_equal(&*m_clip, &*cfg.clip));
        const bool geom_same = m_x == cfg.x && m_y == cfg.y && m_width == cfg.width && m_height == cfg.height &&
                               wlr_box_equal(&m_caster_box, &cfg.caster_box) &&
                               wlr_box_equal(&m_cutout_box, &cfg.cutout_box) &&
                               std::abs(m_caster_radius - cr) < 1e-3f && std::abs(m_cutout_radius - kr) < 1e-3f &&
                               std::abs(m_corner_power - p) < 1e-3f && std::abs(m_softness - s) < 1e-3f && clip_same;
        const bool color_same = (m_color == cfg.color);
        if (geom_same && color_same) {
            return;
        }

        const bool was_visible = is_visible_geometry();
        const bool is_visible = cfg.width > 0 && cfg.height > 0 && cfg.caster_box.width > 0 &&
                                cfg.caster_box.height > 0 && s > 0.0f && cfg.color[3] > 0.0f;

        if (m_enabled && was_visible && (!geom_same || !is_visible)) {
            damage();
        }

        m_x = cfg.x;
        m_y = cfg.y;
        m_width = cfg.width;
        m_height = cfg.height;
        m_caster_box = cfg.caster_box;
        m_cutout_box = cfg.cutout_box;
        m_caster_radius = cr;
        m_cutout_radius = kr;
        m_corner_power = p;
        m_softness = s;
        m_color = cfg.color;
        m_clip = cfg.clip;

        if (m_enabled && is_visible) {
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

    void Buffer::expand_bounds(int origin_x, int origin_y, Bounds& bounds) const noexcept {
        bounds.include(origin_x, origin_y, effective_width(), effective_height());
    }

    Node* Buffer::hit_test(int origin_x, int origin_y, const std::optional<wlr_box>& /*clip_box*/, double lx, double ly,
                           double* sx, double* sy) const noexcept {
        if (!m_buffer || m_opacity <= 0.0f) {
            return nullptr;
        }
        const int w = effective_width();
        const int h = effective_height();
        const wlr_box box{.x = origin_x, .y = origin_y, .width = w, .height = h};
        if (!wlr_box_contains_point(&box, lx, ly)) {
            return nullptr;
        }
        const double local_x = lx - origin_x;
        const double local_y = ly - origin_y;
        if (m_surface) {
            const double surf_x =
                (m_surface->current.width > 0 && w > 0) ? (local_x * m_surface->current.width / w) : local_x;
            const double surf_y =
                (m_surface->current.height > 0 && h > 0) ? (local_y * m_surface->current.height / h) : local_y;
            if (!wlr_surface_point_accepts_input(m_surface, surf_x, surf_y)) {
                return nullptr;
            }
            if (sx) {
                *sx = surf_x;
            }
            if (sy) {
                *sy = surf_y;
            }
            return const_cast<Buffer*>(this);
        }
        if (sx) {
            *sx = local_x;
        }
        if (sy) {
            *sy = local_y;
        }
        return const_cast<Buffer*>(this);
    }

    void Buffer::set_surface(wlr_surface* surface) noexcept {
        if (m_surface == surface) {
            return;
        }
        m_surface = surface;
        bump_scene_generation(m_scene);
    }

    void Buffer::clear_surface(bool send_leave) noexcept {
        if (send_leave && m_surface) {
            for (const auto& entry : m_entered_outputs) {
                wlr_surface_send_leave(m_surface, entry.output);
            }
        }
        if (m_surface || m_primary_output || !m_entered_outputs.empty()) {
            bump_scene_generation(m_scene);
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
        bump_scene_generation(m_scene);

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
        bump_scene_generation(m_scene);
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
        bump_scene_generation(m_scene);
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
        bump_scene_generation(m_scene);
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
            if (prev_primary != nullptr) {
                bump_scene_generation(m_scene);
            }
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
        if (m_primary_output != prev_primary) {
            bump_scene_generation(m_scene);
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
