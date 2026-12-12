#pragma once

#include "frost/config/kdl.hpp"
#include "frost/wlroots.hpp"

#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace frost {

    struct KeyboardConfig {
        int32_t repeat_rate = 25;
        int32_t repeat_delay = 600;
        bool numlock = false;
        std::string layout;
        std::string variant;
        std::string options;
        std::string model;
        std::string rules;

        bool operator==(const KeyboardConfig&) const = default;
    };

    struct MouseConfig {
        bool enabled = true;
        bool natural_scroll = false;
        std::optional<double> accel_speed;
        std::optional<libinput_config_accel_profile> accel_profile;
    };

    struct TouchpadConfig {
        bool enabled = true;
        bool tap_to_click = false;
        bool natural_scroll = false;
        std::optional<bool> disable_while_typing;
        std::optional<bool> disable_while_trackpointing;
        std::optional<double> accel_speed;
        std::optional<libinput_config_accel_profile> accel_profile;
    };

    struct OutputMode {
        int32_t width = 0;
        int32_t height = 0;
        std::optional<int32_t> refresh_mhz;
        bool custom = false;

        bool operator==(const OutputMode&) const = default;
    };

    struct OutputPosition {
        int32_t x = 0;
        int32_t y = 0;

        bool operator==(const OutputPosition&) const = default;
    };

    struct OutputConfig {
        std::string name;
        bool enabled = true;
        std::optional<OutputMode> mode;
        float scale = 1.0f;
        wl_output_transform transform = WL_OUTPUT_TRANSFORM_NORMAL;
        std::optional<OutputPosition> position;
        bool variable_refresh_rate = false;

        bool operator==(const OutputConfig&) const = default;
    };

    struct GesturesConfig {
        bool workspace_swipe = false;
    };

    struct CursorConfig {
        std::string theme;
        uint32_t size = 24;

        bool operator==(const CursorConfig&) const = default;
    };

    enum class Layout : uint8_t {
        Dwindle,
        Master,
        Monocle,
    };

    struct GapsConfig {
        int32_t inner = 0;
        int32_t outer = 0;
        bool smart = false;
    };

    struct BorderConfig {
        int32_t width = 0;
        std::array<float, 4> active_color{0.498f, 0.784f, 1.0f, 1.0f};
        std::array<float, 4> inactive_color{0.2f, 0.2f, 0.2f, 1.0f};
        std::array<float, 4> urgent_color{1.0f, 0.42f, 0.42f, 1.0f};
    };

    struct LayoutConfig {
        Layout mode = Layout::Dwindle;
        GapsConfig gaps{};
        BorderConfig border{};
    };

    struct WorkspaceConfig {
        uint32_t id = 1;
        LayoutConfig layout{};
    };

    struct RoundingConfig {
        int32_t radius = 0;
        float power = 2.0f;
    };

    struct DecorationConfig {
        RoundingConfig rounding{};
    };

    struct AnimationConfig {
        bool enabled = true;
        double slowdown = 1.0;
    };

    struct EnvironmentVariable {
        std::string name;
        std::optional<std::string> value;
    };

    enum class Direction : uint8_t {
        Left = WLR_DIRECTION_LEFT,
        Right = WLR_DIRECTION_RIGHT,
        Up = WLR_DIRECTION_UP,
        Down = WLR_DIRECTION_DOWN,
    };

    namespace action {
        struct Quit {
            bool skip_confirmation = false;
        };
        struct CloseWindow {};
        struct CycleWindow {};
        struct MaximizeWindow {};
        struct FullscreenWindow {};
        struct ToggleFloating {};
        struct FocusWindow {
            Direction direction = Direction::Right;
        };
        struct SwapWindow {
            Direction direction = Direction::Right;
        };

        struct Spawn {
            std::string program;
            std::vector<std::string> args;
        };

        struct FocusWorkspace {
            uint32_t workspace = 1;
        };

        struct MoveToWorkspace {
            uint32_t workspace = 1;
        };
    }

    using Action = std::variant<action::Quit, action::CloseWindow, action::CycleWindow, action::MaximizeWindow,
                                action::FullscreenWindow, action::ToggleFloating, action::FocusWindow,
                                action::SwapWindow, action::Spawn, action::FocusWorkspace, action::MoveToWorkspace>;

    constexpr uint32_t key_modifier_mask =
        WLR_MODIFIER_CTRL | WLR_MODIFIER_ALT | WLR_MODIFIER_LOGO | WLR_MODIFIER_SHIFT;

    struct Keybind {
        uint32_t modifiers = 0;
        xkb_keysym_t keysym = XKB_KEY_NoSymbol;
        std::vector<Action> actions;
        bool repeat = false;
        bool locked = false;
    };

    struct ConfigError {
        std::optional<kdl::SourceLoc> loc;
        std::string message;
    };

    struct ConfigData {
        bool focus_follows_mouse = false;
        bool middle_click_paste = true;
        bool warp_mouse_to_focus = false;
        KeyboardConfig keyboard;
        MouseConfig mouse;
        TouchpadConfig touchpad;
        std::vector<OutputConfig> outputs;
        GesturesConfig gestures;
        CursorConfig cursor;
        LayoutConfig layout;
        std::vector<WorkspaceConfig> workspaces;
        DecorationConfig decoration;
        AnimationConfig animations;
        std::vector<EnvironmentVariable> environment;
        std::vector<Action> autostart;
        std::vector<Keybind> keybinds;
    };

    class Config {
    public:
        explicit Config(wl_event_loop* event_loop, std::optional<std::filesystem::path> custom_path = std::nullopt,
                        uint32_t mod_key = WLR_MODIFIER_LOGO);
        ~Config();

        Config(const Config&) = delete;
        Config& operator=(const Config&) = delete;

        [[nodiscard]] bool focus_follows_mouse() const noexcept { return m_data.focus_follows_mouse; }
        [[nodiscard]] bool middle_click_paste() const noexcept { return m_data.middle_click_paste; }
        [[nodiscard]] bool warp_mouse_to_focus() const noexcept { return m_data.warp_mouse_to_focus; }
        [[nodiscard]] const KeyboardConfig& keyboard() const noexcept { return m_data.keyboard; }
        [[nodiscard]] const MouseConfig& mouse() const noexcept { return m_data.mouse; }
        [[nodiscard]] const TouchpadConfig& touchpad() const noexcept { return m_data.touchpad; }
        [[nodiscard]] const OutputConfig* output_config(const wlr_output* output) const noexcept;
        [[nodiscard]] const GesturesConfig& gestures() const noexcept { return m_data.gestures; }
        [[nodiscard]] const CursorConfig& cursor() const noexcept { return m_data.cursor; }
        [[nodiscard]] const LayoutConfig& layout() const noexcept { return m_data.layout; }
        [[nodiscard]] const LayoutConfig& layout(uint32_t workspace_id) const noexcept;
        [[nodiscard]] const DecorationConfig& decoration() const noexcept { return m_data.decoration; }
        [[nodiscard]] const AnimationConfig& animations() const noexcept { return m_data.animations; }
        [[nodiscard]] std::span<const EnvironmentVariable> environment() const noexcept { return m_data.environment; }
        [[nodiscard]] std::span<const Action> autostart() const noexcept { return m_data.autostart; }
        [[nodiscard]] std::span<const Keybind> keybinds() const noexcept { return m_data.keybinds; }
        [[nodiscard]] std::span<const ConfigError> errors() const noexcept { return m_errors; }
        [[nodiscard]] bool has_errors() const noexcept { return !m_errors.empty(); }

        void set_on_reload(std::move_only_function<void()> callback) { m_on_reload = std::move(callback); }
        void set_on_error(std::move_only_function<void()> callback) { m_on_error = std::move(callback); }
        bool reload();

    private:
        static std::filesystem::path resolve_path(const std::optional<std::filesystem::path>& custom_path);
        void setup_watcher(wl_event_loop* event_loop);
        void update_watches();
        bool load_from_string(std::string_view content, const char* source_name, bool record_errors = true);
        bool fail_load(ConfigError err, bool record_errors);
        bool generate_default_config(std::vector<ConfigError>& errors);

        std::filesystem::path m_path;
        std::filesystem::path m_real_filename;
        uint32_t m_mod_key = WLR_MODIFIER_LOGO;
        int m_inotify_fd = -1;
        wl_event_source* m_inotify_source = nullptr;
        std::vector<int> m_watch_descriptors;
        std::move_only_function<void()> m_on_reload;
        std::move_only_function<void()> m_on_error;
        std::vector<ConfigError> m_errors;

        ConfigData m_data;
    };

}
