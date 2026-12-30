#pragma once

#include "frost/listener.hpp"
#include "frost/wlroots.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace frost {
    class Scene;
    class Window;
}

namespace frost::scene {

    class Tree;
    class Rect;
    class Border;
    class Shadow;
    class Buffer;
    class SceneOutput;
    struct RenderItem;
    struct SceneOutputScratch;

    struct RoundClip {
        wlr_box box{};
        float radius = 0.0f;
        float power = 2.0f;
        bool border_overlap = false;
    };

    enum class NodeType : uint8_t {
        Tree,
        Rect,
        Border,
        Shadow,
        Buffer,
    };

    class TreeAttachment {
    public:
        TreeAttachment() = default;
        virtual ~TreeAttachment() = default;

        TreeAttachment(const TreeAttachment&) = delete;
        TreeAttachment& operator=(const TreeAttachment&) = delete;
        TreeAttachment(TreeAttachment&&) = delete;
        TreeAttachment& operator=(TreeAttachment&&) = delete;
    };

    class Node {
    public:
        virtual ~Node();

        Node(const Node&) = delete;
        Node& operator=(const Node&) = delete;
        Node(Node&&) = delete;
        Node& operator=(Node&&) = delete;

        [[nodiscard]] NodeType type() const noexcept { return m_type; }
        [[nodiscard]] Tree* parent() const noexcept { return m_parent; }
        [[nodiscard]] Scene* scene() const noexcept { return m_scene; }
        [[nodiscard]] int x() const noexcept { return m_x; }
        [[nodiscard]] int y() const noexcept { return m_y; }
        [[nodiscard]] bool enabled() const noexcept { return m_enabled; }
        [[nodiscard]] bool accepts_input() const noexcept { return m_accepts_input; }
        [[nodiscard]] wl_signal* destroy_signal() noexcept { return &m_destroy_signal; }

        void set_position(int x, int y) noexcept;
        void set_enabled(bool enabled) noexcept;
        void set_accepts_input(bool accepts) noexcept { m_accepts_input = accepts; }
        void reparent(Tree* new_parent) noexcept;
        void raise_to_top() noexcept;
        void lower_to_bottom() noexcept;
        void place_below(Node* sibling) noexcept;
        [[nodiscard]] bool coords(int& lx, int& ly) const noexcept;
        void damage() const noexcept;
        void destroy() noexcept;

    protected:
        struct Bounds {
            int min_x = 0;
            int min_y = 0;
            int max_x = 0;
            int max_y = 0;
            bool has_any = false;

            void include(int x, int y, int w, int h) noexcept;
        };

        Node(NodeType type, Scene* scene, Tree* parent) noexcept;
        void detach_from_parent() noexcept;
        void emit_destroy() noexcept;
        virtual void propagate_scene(Scene* scene) noexcept;
        virtual void damage_at(int ox, int oy) const noexcept;
        virtual void expand_bounds(int origin_x, int origin_y, Bounds& bounds) const noexcept = 0;
        [[nodiscard]] virtual Node* hit_test(int origin_x, int origin_y, const std::optional<wlr_box>& clip_box,
                                             double lx, double ly, double* sx, double* sy) const noexcept = 0;

        NodeType m_type;
        Scene* m_scene = nullptr;
        Tree* m_parent = nullptr;
        int m_x = 0;
        int m_y = 0;
        bool m_enabled = true;
        bool m_accepts_input = true;
        bool m_destroy_emitted = false;
        wl_signal m_destroy_signal{};

        friend class Tree;
    };

    class Tree final : public Node {
    public:
        Tree(Scene* scene, Tree* parent) noexcept;
        ~Tree() override;

        Tree(const Tree&) = delete;
        Tree& operator=(const Tree&) = delete;
        Tree(Tree&&) = delete;
        Tree& operator=(Tree&&) = delete;

        [[nodiscard]] std::span<Node* const> children() const noexcept { return m_children; }
        [[nodiscard]] const std::optional<wlr_box>& clip() const noexcept { return m_clip; }
        [[nodiscard]] const std::optional<RoundClip>& round_clip() const noexcept { return m_round_clip; }
        [[nodiscard]] Window* window() const noexcept { return m_window; }

        void set_clip(const std::optional<wlr_box>& clip) noexcept;
        void set_round_clip(const std::optional<RoundClip>& clip) noexcept;
        void set_window(Window* window) noexcept { m_window = window; }
        void set_attachment(std::unique_ptr<TreeAttachment> attachment) noexcept;
        void destroy_children() noexcept;

        [[nodiscard]] Tree* create_tree();
        [[nodiscard]] Rect* create_rect(int w, int h, const std::array<float, 4>& color);
        [[nodiscard]] Border* create_border();
        [[nodiscard]] Shadow* create_shadow();
        [[nodiscard]] Buffer* create_buffer(wlr_buffer* buffer);

        template <typename Fn>
        void for_each_buffer(const Fn& fn) const {
            if (!m_enabled) {
                return;
            }
            int lx = 0;
            int ly = 0;
            static_cast<void>(coords(lx, ly));
            for_each_buffer_impl(lx, ly, fn);
        }

        [[nodiscard]] Node* node_at(double lx, double ly, double* sx, double* sy) const;

    protected:
        void propagate_scene(Scene* scene) noexcept override;
        void expand_bounds(int origin_x, int origin_y, Bounds& bounds) const noexcept override;
        [[nodiscard]] Node* hit_test(int origin_x, int origin_y, const std::optional<wlr_box>& clip_box, double lx,
                                     double ly, double* sx, double* sy) const noexcept override;

    private:
        template <typename Fn>
        void for_each_buffer_impl(int origin_x, int origin_y, const Fn& fn) const;

        std::vector<Node*> m_children;
        std::optional<wlr_box> m_clip;
        std::optional<RoundClip> m_round_clip;
        Window* m_window = nullptr;
        std::unique_ptr<TreeAttachment> m_attachment;

        friend class Node;
    };

    class Rect final : public Node {
    public:
        Rect(Scene* scene, Tree* parent, int w, int h, const std::array<float, 4>& color) noexcept;
        ~Rect() override;

        Rect(const Rect&) = delete;
        Rect& operator=(const Rect&) = delete;
        Rect(Rect&&) = delete;
        Rect& operator=(Rect&&) = delete;

        [[nodiscard]] int width() const noexcept { return m_width; }
        [[nodiscard]] int height() const noexcept { return m_height; }
        [[nodiscard]] const std::array<float, 4>& color() const noexcept { return m_color; }
        [[nodiscard]] const std::optional<wlr_box>& clip() const noexcept { return m_clip; }

        void set_size(int w, int h) noexcept;
        void set_color(const std::array<float, 4>& color) noexcept;
        void set_clip(const std::optional<wlr_box>& clip) noexcept;

    protected:
        void damage_at(int ox, int oy) const noexcept override;
        void expand_bounds(int origin_x, int origin_y, Bounds& bounds) const noexcept override;
        [[nodiscard]] Node* hit_test(int origin_x, int origin_y, const std::optional<wlr_box>& clip_box, double lx,
                                     double ly, double* sx, double* sy) const noexcept override;

    private:
        int m_width = 0;
        int m_height = 0;
        std::array<float, 4> m_color{0.0f, 0.0f, 0.0f, 0.0f};
        std::optional<wlr_box> m_clip;
    };

    class Border final : public Node {
    public:
        Border(Scene* scene, Tree* parent) noexcept;
        ~Border() override;

        Border(const Border&) = delete;
        Border& operator=(const Border&) = delete;
        Border(Border&&) = delete;
        Border& operator=(Border&&) = delete;

        [[nodiscard]] int width() const noexcept { return m_width; }
        [[nodiscard]] int height() const noexcept { return m_height; }
        [[nodiscard]] const std::array<float, 4>& color() const noexcept { return m_color; }
        [[nodiscard]] int border_width() const noexcept { return m_border_width; }
        [[nodiscard]] float corner_radius() const noexcept { return m_corner_radius; }
        [[nodiscard]] float corner_power() const noexcept { return m_corner_power; }
        [[nodiscard]] const std::optional<wlr_box>& clip() const noexcept { return m_clip; }

        void set_size(int w, int h) noexcept;
        void set_color(const std::array<float, 4>& color) noexcept;
        void set_border(int border_width, float inner_radius, float power = 2.0f) noexcept;
        void set_clip(const std::optional<wlr_box>& clip) noexcept;

    protected:
        void damage_at(int ox, int oy) const noexcept override;
        void expand_bounds(int origin_x, int origin_y, Bounds& bounds) const noexcept override;
        [[nodiscard]] Node* hit_test(int origin_x, int origin_y, const std::optional<wlr_box>& clip_box, double lx,
                                     double ly, double* sx, double* sy) const noexcept override;

    private:
        int m_width = 0;
        int m_height = 0;
        std::array<float, 4> m_color{0.0f, 0.0f, 0.0f, 0.0f};
        int m_border_width = 0;
        float m_corner_radius = 0.0f;
        float m_corner_power = 2.0f;
        std::optional<wlr_box> m_clip;
    };

    class Shadow final : public Node {
    public:
        struct Config {
            int x = 0;
            int y = 0;
            int width = 0;
            int height = 0;
            wlr_box caster_box{};
            float caster_radius = 0.0f;
            wlr_box cutout_box{};
            float cutout_radius = 0.0f;
            float corner_power = 2.0f;
            float softness = 0.0f;
            std::array<float, 4> color{0.0f, 0.0f, 0.0f, 0.0f};
            std::optional<wlr_box> clip;
        };

        Shadow(Scene* scene, Tree* parent) noexcept;
        ~Shadow() override;

        Shadow(const Shadow&) = delete;
        Shadow& operator=(const Shadow&) = delete;
        Shadow(Shadow&&) = delete;
        Shadow& operator=(Shadow&&) = delete;

        [[nodiscard]] int width() const noexcept { return m_width; }
        [[nodiscard]] int height() const noexcept { return m_height; }
        [[nodiscard]] const std::array<float, 4>& color() const noexcept { return m_color; }
        [[nodiscard]] const wlr_box& caster_box() const noexcept { return m_caster_box; }
        [[nodiscard]] const wlr_box& cutout_box() const noexcept { return m_cutout_box; }
        [[nodiscard]] float caster_radius() const noexcept { return m_caster_radius; }
        [[nodiscard]] float cutout_radius() const noexcept { return m_cutout_radius; }
        [[nodiscard]] float corner_power() const noexcept { return m_corner_power; }
        [[nodiscard]] float softness() const noexcept { return m_softness; }
        [[nodiscard]] const std::optional<wlr_box>& clip() const noexcept { return m_clip; }

        void configure(const Config& cfg) noexcept;

    protected:
        void damage_at(int ox, int oy) const noexcept override;
        void expand_bounds(int origin_x, int origin_y, Bounds& bounds) const noexcept override;
        [[nodiscard]] Node* hit_test(int origin_x, int origin_y, const std::optional<wlr_box>& clip_box, double lx,
                                     double ly, double* sx, double* sy) const noexcept override;

    private:
        [[nodiscard]] bool is_visible_geometry() const noexcept {
            return m_width > 0 && m_height > 0 && m_caster_box.width > 0 && m_caster_box.height > 0 &&
                   m_softness > 0.0f && m_color[3] > 0.0f;
        }

        int m_width = 0;
        int m_height = 0;
        std::array<float, 4> m_color{0.0f, 0.0f, 0.0f, 0.0f};
        wlr_box m_caster_box{};
        wlr_box m_cutout_box{};
        float m_caster_radius = 0.0f;
        float m_cutout_radius = 0.0f;
        float m_corner_power = 2.0f;
        float m_softness = 0.0f;
        std::optional<wlr_box> m_clip;
    };

    class Buffer final : public Node {
    public:
        Buffer(Scene* scene, Tree* parent, wlr_buffer* buffer) noexcept;
        ~Buffer() override;

        Buffer(const Buffer&) = delete;
        Buffer& operator=(const Buffer&) = delete;
        Buffer(Buffer&&) = delete;
        Buffer& operator=(Buffer&&) = delete;

        [[nodiscard]] wlr_buffer* raw_buffer() const noexcept { return m_buffer; }
        [[nodiscard]] wlr_surface* surface() const noexcept { return m_surface; }
        [[nodiscard]] const wlr_fbox& src_box() const noexcept { return m_src_box; }
        [[nodiscard]] int effective_width() const noexcept {
            if (m_dst_width > 0) {
                return m_dst_width;
            }
            if (!m_buffer) {
                return 0;
            }
            const bool rotated = (m_transform & WL_OUTPUT_TRANSFORM_90) != 0;
            return rotated ? m_buffer->height : m_buffer->width;
        }
        [[nodiscard]] int effective_height() const noexcept {
            if (m_dst_height > 0) {
                return m_dst_height;
            }
            if (!m_buffer) {
                return 0;
            }
            const bool rotated = (m_transform & WL_OUTPUT_TRANSFORM_90) != 0;
            return rotated ? m_buffer->width : m_buffer->height;
        }
        [[nodiscard]] wl_output_transform transform() const noexcept { return m_transform; }
        [[nodiscard]] wlr_scale_filter_mode filter_mode() const noexcept { return m_filter_mode; }
        [[nodiscard]] float opacity() const noexcept { return m_opacity; }
        [[nodiscard]] wlr_color_encoding color_encoding() const noexcept { return m_color_encoding; }
        [[nodiscard]] wlr_color_range color_range() const noexcept { return m_color_range; }
        [[nodiscard]] wlr_color_transfer_function transfer_function() const noexcept { return m_transfer_function; }
        [[nodiscard]] const std::optional<wlr_color_primaries>& primaries() const noexcept { return m_primaries; }
        [[nodiscard]] wlr_output* primary_output() const noexcept { return m_primary_output; }

        void set_buffer(wlr_buffer* buffer, const pixman_region32_t* damage = nullptr) noexcept;
        void set_surface(wlr_surface* surface) noexcept;
        void clear_surface(bool send_leave) noexcept;
        void set_source_box(const wlr_fbox& box) noexcept;
        void set_dest_size(int w, int h) noexcept;
        void set_transform(wl_output_transform tr) noexcept;
        void set_filter_mode(wlr_scale_filter_mode mode) noexcept;
        void set_opacity(float opacity) noexcept;
        void set_color_encoding(wlr_color_encoding enc) noexcept;
        void set_color_range(wlr_color_range range) noexcept;
        void set_transfer_function(wlr_color_transfer_function tf) noexcept;
        void set_primaries(std::optional<wlr_color_primaries> primaries) noexcept;

        [[nodiscard]] Buffer* clone_into(Tree* parent) const;
        [[nodiscard]] wlr_texture* acquire_texture(wlr_renderer* renderer) noexcept;
        void sync_output_enter(wlr_output* output, bool visible, int overlap_area = 0) noexcept;

    protected:
        void expand_bounds(int origin_x, int origin_y, Bounds& bounds) const noexcept override;
        [[nodiscard]] Node* hit_test(int origin_x, int origin_y, const std::optional<wlr_box>& clip_box, double lx,
                                     double ly, double* sx, double* sy) const noexcept override;

    private:
        struct EnteredOutput {
            wlr_output* output = nullptr;
            int overlap_area = 0;
        };

        void release_texture() noexcept;

        wlr_buffer* m_buffer = nullptr;
        wlr_texture* m_texture = nullptr;
        wlr_surface* m_surface = nullptr;
        wlr_fbox m_src_box{};
        int m_dst_width = 0;
        int m_dst_height = 0;
        wl_output_transform m_transform = WL_OUTPUT_TRANSFORM_NORMAL;
        wlr_scale_filter_mode m_filter_mode = WLR_SCALE_FILTER_BILINEAR;
        float m_opacity = 1.0f;
        wlr_color_encoding m_color_encoding = WLR_COLOR_ENCODING_NONE;
        wlr_color_range m_color_range = WLR_COLOR_RANGE_NONE;
        wlr_color_transfer_function m_transfer_function = static_cast<wlr_color_transfer_function>(0);
        std::optional<wlr_color_primaries> m_primaries;
        wlr_output* m_primary_output = nullptr;
        std::vector<EnteredOutput> m_entered_outputs;
    };

    class LayerSurface {
    public:
        LayerSurface(Tree* parent, wlr_layer_surface_v1* layer_surface);
        ~LayerSurface();

        LayerSurface(const LayerSurface&) = delete;
        LayerSurface& operator=(const LayerSurface&) = delete;

        [[nodiscard]] Tree* tree() const noexcept { return m_tree; }
        void configure(const wlr_box& full_area, wlr_box& usable_area) noexcept;

    private:
        wlr_layer_surface_v1* m_layer_surface = nullptr;
        Tree* m_tree = nullptr;
        uint32_t m_configured_width = 0;
        uint32_t m_configured_height = 0;
        WlListener m_tree_destroy;
    };

    class SceneOutput {
    public:
        SceneOutput(Scene& scene, wlr_output* output);
        ~SceneOutput();

        SceneOutput(const SceneOutput&) = delete;
        SceneOutput& operator=(const SceneOutput&) = delete;

        [[nodiscard]] wlr_output* raw() const noexcept { return m_output; }
        void set_layout_output(wlr_output_layout_output* layout_output) noexcept;
        void set_position(int x, int y) noexcept;
        void damage_whole() noexcept;
        void damage_layout_box(const wlr_box& box) noexcept;
        void set_gamma_control(wlr_gamma_control_v1* control) noexcept;
        [[nodiscard]] bool needs_frame() const noexcept;
        [[nodiscard]] bool build_state(wlr_output_state* state);
        void on_commit_failed() noexcept;
        void send_frame_done(const timespec* when) noexcept;

    private:
        void on_output_commit(const wlr_output_event_commit* event);
        void on_output_damage(const wlr_output_event_damage* event);
        void on_output_needs_frame();
        void on_output_destroy();
        void clear_sw_gamma_transform() noexcept;
        void fail_gamma_control() noexcept;
        [[nodiscard]] bool apply_gamma_control(wlr_output_state* state) noexcept;
        void destroy_timelines() noexcept;
        void invalidate_frame_done_cache() noexcept;
        void note_scanout_candidate(wlr_surface* surface) noexcept;
        void update_scanout_feedback(wlr_surface* surface) noexcept;
        [[nodiscard]] bool try_direct_scanout(wlr_output_state* state, std::span<const RenderItem> items, int phys_w,
                                              int phys_h, wlr_surface*& candidate_surface) noexcept;
        void record_render_pass(wlr_render_pass* pass, std::span<RenderItem> items, pixman_region32_t* remaining,
                                pixman_region32_t* frame_damage, wlr_buffer* buffer) const noexcept;
        void attach_sync_timelines(wlr_output_state* state, std::span<const RenderItem> items,
                                   uint64_t next_in_point) noexcept;

        Scene& m_scene;
        wlr_output* m_output = nullptr;
        wlr_output_layout_output* m_layout_output = nullptr;
        wlr_damage_ring m_damage_ring{};
        int m_x = 0;
        int m_y = 0;
        wlr_gamma_control_v1* m_gamma_control = nullptr;
        wlr_color_transform* m_sw_gamma_transform = nullptr;
        bool m_gamma_dirty = false;
        bool m_pending_gamma_commit = false;
        bool m_force_damage = true;
        bool m_prev_scanout = false;
        uint8_t m_scanout_feedback_debounce = 0;
        wlr_surface* m_scanout_feedback_surface = nullptr;
        wlr_drm_syncobj_timeline* m_in_timeline = nullptr;
        uint64_t m_in_point = 0;
        wlr_drm_syncobj_timeline* m_out_timeline = nullptr;
        uint64_t m_out_point = 0;
        uint64_t m_pending_out_point = 0;
        std::unique_ptr<SceneOutputScratch> m_scratch;
        uint64_t m_frame_done_generation = 0;
        bool m_frame_done_valid = false;

        ListenerGroup m_listeners;
        WlListener m_output_destroy;
        WlListener m_layout_destroy;
        WlListener m_feedback_destroy;
    };

    [[nodiscard]] inline bool intersect_clip_box(const std::optional<wlr_box>& outer, const wlr_box& local, int ox,
                                                 int oy, std::optional<wlr_box>& out) noexcept {
        if (local.width <= 0 || local.height <= 0) {
            return false;
        }
        wlr_box c = local;
        c.x += ox;
        c.y += oy;
        if (!outer) {
            out = c;
            return true;
        }
        wlr_box inter{};
        if (!wlr_box_intersection(&inter, &*outer, &c)) {
            return false;
        }
        out = inter;
        return true;
    }

    void subtract_rounded_corners(pixman_region32_t* region, const wlr_box& box, float radius) noexcept;
    void subtract_hollow_cutout(pixman_region32_t* region, const wlr_box& cutout, float radius) noexcept;

    Tree* create_subsurface_tree(Tree* parent, wlr_surface* surface);
    [[nodiscard]] Tree* create_xdg_surface(Tree* parent, wlr_xdg_surface* xdg_surface,
                                           Tree** surface_tree_out = nullptr);
    Tree* create_drag_icon(Tree* parent, wlr_drag_icon* drag_icon);

    template <typename Fn>
    void Tree::for_each_buffer_impl(int origin_x, int origin_y, const Fn& fn) const {
        for (Node* child : m_children) {
            if (!child->enabled()) {
                continue;
            }
            const int cx = origin_x + child->x();
            const int cy = origin_y + child->y();
            if (child->type() == NodeType::Buffer) {
                fn(static_cast<Buffer*>(child), cx, cy);
            } else if (child->type() == NodeType::Tree) {
                static_cast<const Tree*>(child)->for_each_buffer_impl(cx, cy, fn);
            }
        }
    }

}
