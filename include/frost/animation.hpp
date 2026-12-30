#pragma once

#include "frost/scene.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <memory>
#include <optional>
#include <span>
#include <variant>
#include <vector>

namespace frost {

    class Output;
    class Workspace;
    class Window;
    struct BorderConfig;

    using Clock = std::chrono::steady_clock;
    using TimePoint = Clock::time_point;

    [[nodiscard]] inline double elapsed_seconds(TimePoint from, TimePoint to) noexcept {
        return std::chrono::duration<double>(to - from).count();
    }

    [[nodiscard]] inline double step_dt(TimePoint from, TimePoint to, double max_dt, double slowdown) noexcept {
        return std::clamp(elapsed_seconds(from, to), 0.0, max_dt) / std::max(0.001, slowdown);
    }

    [[nodiscard]] inline double open_close_scale(double progress) noexcept {
        return 0.90 + (0.10 * std::clamp(progress, 0.0, 1.0));
    }

    [[nodiscard]] inline int scaled_extent(int extent, double scale) noexcept {
        return std::max(1, static_cast<int>(std::round(extent * scale)));
    }

    [[nodiscard]] inline int center_offset(int total, int scaled) noexcept {
        return (total - scaled) / 2;
    }

    struct SpringConfig {
        double stiffness = 800.0;
        double damping_ratio = 1.0;
        double pos_epsilon = 0.5;
        double vel_epsilon = 1.0;
    };

    class Spring {
    public:
        explicit Spring(double initial = 0.0, SpringConfig config = {}) noexcept
            : m_value(initial), m_target(initial), m_config(config) {}

        void reset(double value, double velocity = 0.0) noexcept {
            m_value = value;
            m_target = value;
            m_velocity = velocity;
        }

        void set_target(double target) noexcept { m_target = target; }

        [[nodiscard]] double value() const noexcept { return m_value; }
        [[nodiscard]] double velocity() const noexcept { return m_velocity; }
        [[nodiscard]] const SpringConfig& config() const noexcept { return m_config; }

        [[nodiscard]] bool is_settled() const noexcept {
            return std::abs(m_value - m_target) < m_config.pos_epsilon && std::abs(m_velocity) < m_config.vel_epsilon;
        }

        void advance(double dt) noexcept;

    private:
        double m_value = 0.0;
        double m_target = 0.0;
        double m_velocity = 0.0;
        SpringConfig m_config;
    };

    class ClosingWindow {
    public:
        ClosingWindow() = default;
        ~ClosingWindow();

        ClosingWindow(const ClosingWindow&) = delete;
        ClosingWindow& operator=(const ClosingWindow&) = delete;
        ClosingWindow(ClosingWindow&&) = delete;
        ClosingWindow& operator=(ClosingWindow&&) = delete;

        [[nodiscard]] static std::unique_ptr<ClosingWindow>
        capture(scene::Tree* parent, const Window& window, const BorderConfig& border_cfg, double initial_progress);

        [[nodiscard]] scene::Tree* tree() const noexcept { return m_tree; }
        [[nodiscard]] bool is_floating() const noexcept { return m_is_floating; }
        bool step(TimePoint now, double slowdown) noexcept;

    private:
        struct Buffer {
            scene::Buffer* buffer = nullptr;
            int rel_x = 0;
            int rel_y = 0;
            int width = 0;
            int height = 0;
            float base_opacity = 1.0f;
        };

        void apply_transform(double progress) noexcept;

        scene::Tree* m_tree = nullptr;
        scene::Tree* m_content_tree = nullptr;
        std::vector<Buffer> m_buffers;
        Border m_border;
        Shadow m_shadow;
        std::array<float, 4> m_border_color{0.0f, 0.0f, 0.0f, 0.0f};
        wlr_box m_box{};
        std::optional<wlr_box> m_clip;
        std::optional<wlr_box> m_output_box;
        int m_border_width = 0;
        int m_corner_radius = 0;
        float m_corner_power = 2.0f;
        bool m_shadow_active = false;
        bool m_is_floating = false;
        Spring m_spring{1.0, {.stiffness = 1000.0, .damping_ratio = 1.0, .pos_epsilon = 0.005, .vel_epsilon = 0.05}};
        TimePoint m_last_time{};
    };

    class SlideStrip {
    public:
        struct Entry {
            Workspace* workspace = nullptr;
            int offset = 0;
        };

        using EvictFn = void (*)(Workspace*) noexcept;

        [[nodiscard]] Workspace* current() const noexcept { return m_current; }
        [[nodiscard]] int span() const noexcept { return m_span; }
        [[nodiscard]] double value() const noexcept { return m_spring.value(); }
        [[nodiscard]] double velocity() const noexcept { return m_spring.velocity(); }
        [[nodiscard]] bool is_settled() const noexcept { return m_spring.is_settled(); }
        [[nodiscard]] const SpringConfig& config() const noexcept { return m_spring.config(); }
        [[nodiscard]] std::span<const Entry> entries() const noexcept { return m_entries; }

        void reset_pair(Workspace* from, Workspace* to, int span, int outgoing_offset, double start_x, double start_v);
        void transition(Workspace* from, uint32_t from_id, Workspace* to, uint32_t to_id, int span,
                        EvictFn on_evict = nullptr);
        void advance(double dt, EvictFn on_evict = nullptr) noexcept;

    private:
        void prune(Workspace* keep_a, Workspace* keep_b, EvictFn on_evict) noexcept;

        Spring m_spring{};
        Workspace* m_current = nullptr;
        std::vector<Entry> m_entries;
        int m_span = 0;
    };

    class WorkspaceAnimation {
    public:
        WorkspaceAnimation() = default;

        void start(Workspace& from, Workspace& to, int span);
        void begin_swipe(Output& output) noexcept;
        void update_swipe(Output& output, double dx, bool natural_scroll);
        Workspace* end_swipe(Output& output);
        void step(Output& output) noexcept;
        void cancel() noexcept;

        [[nodiscard]] bool is_active() const noexcept { return std::holds_alternative<Sliding>(m_state); }
        [[nodiscard]] bool is_busy() const noexcept { return !std::holds_alternative<Idle>(m_state); }

    private:
        struct Idle {};

        struct Swiping {
            Workspace* current = nullptr;
            Workspace* target = nullptr;
            int target_offset = 0;
            double progress = 0.0;
            double velocity = 0.0;
            std::optional<TimePoint> last_time = std::nullopt;
        };

        struct Sliding {
            SlideStrip strip{};
            TimePoint last_time{};
        };

        static void apply_positions(Workspace* anchor, std::span<const SlideStrip::Entry> entries, int span,
                                    int current_x) noexcept;
        static void apply_strip(const SlideStrip& strip) noexcept;

        std::variant<Idle, Swiping, Sliding> m_state;
    };

    class WindowAnimation {
    public:
        struct StepResult {
            bool active = false;
            bool opening_changed = false;
        };

        WindowAnimation() = default;

        [[nodiscard]] int base_x() const noexcept { return m_base_x; }
        [[nodiscard]] int base_y() const noexcept { return m_base_y; }
        [[nodiscard]] int target_x() const noexcept { return m_target_x; }
        [[nodiscard]] int target_y() const noexcept { return m_target_y; }
        [[nodiscard]] bool is_moving() const noexcept { return m_moving; }
        [[nodiscard]] bool is_opening() const noexcept { return m_opening; }
        [[nodiscard]] bool is_active() const noexcept { return m_moving || m_opening; }
        [[nodiscard]] double open_progress() const noexcept {
            return m_opening ? std::clamp(m_open_spring.value(), 0.0, 1.0) : 1.0;
        }
        [[nodiscard]] bool has_initial_position() const noexcept { return m_has_initial_position; }

        void set_base(int x, int y) noexcept {
            m_base_x = x;
            m_base_y = y;
        }
        void set_target(int x, int y) noexcept {
            m_target_x = x;
            m_target_y = y;
        }
        void set_has_initial_position(bool has) noexcept { m_has_initial_position = has; }

        void start_open(TimePoint now) noexcept;
        void finish_open() noexcept;
        [[nodiscard]] bool update_move(TimePoint now) noexcept;
        [[nodiscard]] StepResult step(TimePoint now, double slowdown) noexcept;
        [[nodiscard]] bool snap() noexcept;

    private:
        Spring m_spring_x{};
        Spring m_spring_y{};
        Spring m_open_spring{1.0,
                             {.stiffness = 900.0, .damping_ratio = 1.0, .pos_epsilon = 0.005, .vel_epsilon = 0.05}};
        TimePoint m_last_time{};
        int m_base_x = 0;
        int m_base_y = 0;
        int m_target_x = 0;
        int m_target_y = 0;
        bool m_moving = false;
        bool m_opening = false;
        bool m_has_initial_position = false;
    };

}
