#include "frost/config/parser.hpp"
#include "frost/config/kdl.hpp"
#include "frost/util.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <limits>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace frost::config {

    namespace {

        bool parse_combo(std::string_view combo, uint32_t& modifiers, xkb_keysym_t& keysym, uint32_t mod_key) {
            modifiers = 0;
            keysym = XKB_KEY_NoSymbol;
            std::string key_name;

            for (auto part : std::views::split(combo, '+')) {
                std::string_view token(part.begin(), part.end());
                while (!token.empty() && std::isspace(static_cast<unsigned char>(token.front()))) {
                    token.remove_prefix(1);
                }
                while (!token.empty() && std::isspace(static_cast<unsigned char>(token.back()))) {
                    token.remove_suffix(1);
                }

                if (token.empty() || !key_name.empty()) {
                    return false;
                }

                if (iequals(token, "ctrl") || iequals(token, "control")) {
                    modifiers |= WLR_MODIFIER_CTRL;
                } else if (iequals(token, "alt") || iequals(token, "mod1")) {
                    modifiers |= WLR_MODIFIER_ALT;
                } else if (iequals(token, "super") || iequals(token, "mod4") || iequals(token, "logo")) {
                    modifiers |= WLR_MODIFIER_LOGO;
                } else if (iequals(token, "mod")) {
                    modifiers |= mod_key;
                } else if (iequals(token, "shift")) {
                    modifiers |= WLR_MODIFIER_SHIFT;
                } else {
                    key_name = token;
                }
            }

            if (key_name.empty()) {
                return false;
            }

            keysym = xkb_keysym_to_lower(xkb_keysym_from_name(key_name.c_str(), XKB_KEYSYM_CASE_INSENSITIVE));
            return keysym != XKB_KEY_NoSymbol;
        }

        struct SchemaParser {
            std::vector<ConfigError>& errors;

            template <typename... Args>
            void error(kdl::SourceLoc loc, std::format_string<Args...> fmt, Args&&... args) const {
                errors.push_back(ConfigError{.loc = loc, .message = std::format(fmt, std::forward<Args>(args)...)});
            }

            bool parse_int(const kdl::Node& node, int32_t& out, int32_t min = 0) const {
                if (node.args.empty()) {
                    error(node.loc, "{} requires an integer argument", node.name);
                    return false;
                }
                const auto raw = node.args[0].as_int();
                if (!raw) {
                    error(node.args[0].loc, "{} requires an integer argument", node.name);
                    return false;
                }
                if (*raw < min || *raw > std::numeric_limits<int32_t>::max()) {
                    error(node.args[0].loc, "invalid {} '{}' (must be >= {})", node.name, *raw, min);
                    return false;
                }
                out = static_cast<int32_t>(*raw);
                return true;
            }

            bool parse_int(const kdl::Node& node, uint32_t& out, int32_t min = 0) const {
                int32_t val = 0;
                if (parse_int(node, val, min)) {
                    out = static_cast<uint32_t>(val);
                    return true;
                }
                return false;
            }

            bool parse_double(const kdl::Node& node, double& out, double min, double max) const {
                if (node.args.empty()) {
                    error(node.loc, "{} requires a number argument", node.name);
                    return false;
                }
                const auto val = node.args[0].as_double();
                if (!val) {
                    error(node.args[0].loc, "{} requires a number argument", node.name);
                    return false;
                }
                if (!std::isfinite(*val) || *val < min || *val > max) {
                    error(node.args[0].loc, "invalid {} '{:g}' (must be between {:g} and {:g})", node.name, *val, min,
                          max);
                    return false;
                }
                out = *val;
                return true;
            }

            bool parse_float(const kdl::Node& node, float& out, double min, double max) const {
                double val = 0.0;
                if (parse_double(node, val, min, max)) {
                    out = static_cast<float>(val);
                    return true;
                }
                return false;
            }

            std::optional<std::string> parse_string(const kdl::Node& node) const {
                if (node.args.empty()) {
                    error(node.loc, "{} requires a string argument", node.name);
                    return std::nullopt;
                }
                const auto str = node.args[0].as_string();
                if (!str) {
                    error(node.args[0].loc, "{} requires a string argument", node.name);
                    return std::nullopt;
                }
                return std::string(*str);
            }

            void parse_string(const kdl::Node& node, std::string& out) const {
                if (auto val = parse_string(node)) {
                    out = std::move(*val);
                }
            }

            template <typename T, size_t N>
                requires std::is_enum_v<T>
            std::optional<T> parse_enum(const kdl::Node& node,
                                        const std::array<std::pair<std::string_view, T>, N>& table,
                                        std::string_view label = {}) const {
                auto str_opt = parse_string(node);
                if (!str_opt) {
                    return std::nullopt;
                }
                for (const auto& [name, val] : table) {
                    if (iequals(*str_opt, name)) {
                        return val;
                    }
                }
                std::string expected;
                for (const auto& entry : table) {
                    if (!expected.empty()) {
                        expected.append(", ");
                    }
                    expected.push_back('\'');
                    expected.append(entry.first);
                    expected.push_back('\'');
                }
                error(node.args[0].loc, "invalid {} '{}' (expected {})", label.empty() ? node.name : label, *str_opt,
                      expected);
                return std::nullopt;
            }

            template <typename T, size_t N>
                requires std::is_enum_v<T>
            void parse_enum(const kdl::Node& node, const std::array<std::pair<std::string_view, T>, N>& table, T& out,
                            std::string_view label = {}) const {
                if (auto val = parse_enum(node, table, label)) {
                    out = *val;
                }
            }

            template <typename T, size_t N>
                requires std::is_enum_v<T>
            void parse_enum(const kdl::Node& node, const std::array<std::pair<std::string_view, T>, N>& table,
                            std::optional<T>& out, std::string_view label = {}) const {
                if (auto val = parse_enum(node, table, label)) {
                    out = val;
                }
            }

            static constexpr auto direction_table = std::to_array<std::pair<std::string_view, Direction>>({
                {"left", Direction::Left},
                {"right", Direction::Right},
                {"up", Direction::Up},
                {"down", Direction::Down},
            });

            std::optional<Action> parse_action(const kdl::Node& action_node) const {
                const std::string_view action_name = action_node.name;

                if (iequals(action_name, "quit")) {
                    bool skip_confirmation = false;
                    for (const auto& arg : action_node.args) {
                        const auto flag = arg.as_string();
                        if (!flag) {
                            error(arg.loc, "quit requires a string flag");
                            return std::nullopt;
                        }
                        if (iequals(*flag, "skip-confirmation")) {
                            skip_confirmation = true;
                        } else {
                            error(arg.loc, "unknown flag '{}' in quit", *flag);
                            return std::nullopt;
                        }
                    }
                    if (!action_node.properties.empty()) {
                        error(action_node.properties[0].loc,
                              "quit does not accept properties (use 'quit skip-confirmation')");
                        return std::nullopt;
                    }
                    return action::Quit{.skip_confirmation = skip_confirmation};
                }
                if (iequals(action_name, "close-window")) {
                    return action::CloseWindow{};
                }
                if (iequals(action_name, "cycle-window")) {
                    return action::CycleWindow{};
                }
                if (iequals(action_name, "maximize-window")) {
                    return action::MaximizeWindow{};
                }
                if (iequals(action_name, "fullscreen-window")) {
                    return action::FullscreenWindow{};
                }
                if (iequals(action_name, "toggle-floating")) {
                    return action::ToggleFloating{};
                }
                if (iequals(action_name, "focus-window")) {
                    if (auto dir = parse_enum(action_node, direction_table, "direction")) {
                        return action::FocusWindow{*dir};
                    }
                    return std::nullopt;
                }
                if (iequals(action_name, "swap-window")) {
                    if (auto dir = parse_enum(action_node, direction_table, "direction")) {
                        return action::SwapWindow{*dir};
                    }
                    return std::nullopt;
                }
                if (iequals(action_name, "focus-workspace")) {
                    uint32_t ws = 0;
                    if (parse_int(action_node, ws, 1)) {
                        return action::FocusWorkspace{ws};
                    }
                    return std::nullopt;
                }
                if (iequals(action_name, "move-window-to-workspace")) {
                    uint32_t ws = 0;
                    if (parse_int(action_node, ws, 1)) {
                        return action::MoveToWorkspace{ws};
                    }
                    return std::nullopt;
                }
                if (iequals(action_name, "spawn")) {
                    auto program = parse_string(action_node);
                    if (!program) {
                        return std::nullopt;
                    }

                    std::vector<std::string> args;
                    args.reserve(action_node.args.size() - 1);
                    for (size_t i = 1; i < action_node.args.size(); ++i) {
                        if (auto arg = action_node.args[i].as_string()) {
                            args.emplace_back(*arg);
                        } else {
                            error(action_node.args[i].loc, "spawn argument {} for '{}' must be a string", i, *program);
                            return std::nullopt;
                        }
                    }

                    return action::Spawn{
                        .program = std::move(*program),
                        .args = std::move(args),
                    };
                }
                if (iequals(action_name, "spawn-sh")) {
                    if (auto command = parse_string(action_node)) {
                        return action::Spawn{
                            .program = "/bin/sh",
                            .args = {"-c", std::move(*command)},
                        };
                    }
                    return std::nullopt;
                }

                return std::nullopt;
            }

            void parse_binds(std::vector<Keybind>& keybinds, const kdl::Node& binds_node, uint32_t mod_key) const {
                for (const auto& bind_node : binds_node.children) {
                    const std::string_view combo = bind_node.name;
                    uint32_t modifiers = 0;
                    xkb_keysym_t keysym = XKB_KEY_NoSymbol;

                    if (!parse_combo(combo, modifiers, keysym, mod_key)) {
                        error(bind_node.loc, "invalid keybind '{}'", combo);
                        continue;
                    }

                    bool repeat = false;
                    bool locked = false;

                    for (const auto& arg : bind_node.args) {
                        const auto flag = arg.as_string();
                        if (!flag) {
                            error(arg.loc, "bind '{}' arguments must be strings", combo);
                            continue;
                        }
                        if (iequals(*flag, "repeat")) {
                            repeat = true;
                        } else if (iequals(*flag, "locked")) {
                            locked = true;
                        } else {
                            error(arg.loc, "unknown flag '{}' in bind '{}'", *flag, combo);
                        }
                    }

                    std::vector<Action> actions;
                    for (const auto& action_node : bind_node.children) {
                        const size_t errors_before = errors.size();
                        auto action_opt = parse_action(action_node);
                        if (!action_opt) {
                            if (errors.size() == errors_before) {
                                error(action_node.loc, "unknown action '{}' in bind '{}'", action_node.name, combo);
                            }
                            continue;
                        }

                        actions.push_back(std::move(*action_opt));
                    }

                    if (!actions.empty()) {
                        Keybind bind{
                            .modifiers = modifiers,
                            .keysym = keysym,
                            .actions = std::move(actions),
                            .repeat = repeat,
                            .locked = locked,
                        };
                        auto it = std::ranges::find_if(keybinds, [&](const Keybind& existing) {
                            return existing.modifiers == modifiers && existing.keysym == keysym;
                        });
                        if (it != keybinds.end()) {
                            *it = std::move(bind);
                        } else {
                            keybinds.push_back(std::move(bind));
                        }
                    }
                }
            }

            std::optional<bool> parse_bool(const kdl::Node& node) const {
                if (node.args.empty()) {
                    return true;
                }
                if (const auto val = node.args[0].as_bool()) {
                    return val;
                }
                error(node.args[0].loc, "{} requires a boolean or no argument", node.name);
                return std::nullopt;
            }

            void parse_bool(const kdl::Node& node, bool& out) const {
                if (auto val = parse_bool(node)) {
                    out = *val;
                }
            }

            void parse_bool(const kdl::Node& node, std::optional<bool>& out) const {
                if (auto val = parse_bool(node)) {
                    out = val;
                }
            }

            void parse_off(const kdl::Node& node, bool& enabled) const {
                if (auto off = parse_bool(node)) {
                    enabled = !*off;
                }
            }

            void parse_keyboard(KeyboardConfig& keyboard, const kdl::Node& keyboard_node) const {
                for (const auto& child : keyboard_node.children) {
                    const std::string_view name = child.name;
                    if (iequals(name, "repeat-rate")) {
                        parse_int(child, keyboard.repeat_rate);
                    } else if (iequals(name, "repeat-delay")) {
                        parse_int(child, keyboard.repeat_delay, 1);
                    } else if (iequals(name, "numlock")) {
                        parse_bool(child, keyboard.numlock);
                    } else if (iequals(name, "layout")) {
                        parse_string(child, keyboard.layout);
                    } else if (iequals(name, "variant")) {
                        parse_string(child, keyboard.variant);
                    } else if (iequals(name, "options")) {
                        parse_string(child, keyboard.options);
                    } else if (iequals(name, "model")) {
                        parse_string(child, keyboard.model);
                    } else if (iequals(name, "rules")) {
                        parse_string(child, keyboard.rules);
                    } else {
                        error(child.loc, "unknown keyboard setting '{}'", name);
                    }
                }
            }

            void parse_accel_speed(const kdl::Node& node, std::optional<double>& out) const {
                double speed = 0.0;
                if (parse_double(node, speed, -1.0, 1.0)) {
                    out = speed;
                }
            }

            static constexpr auto accel_profile_table =
                std::to_array<std::pair<std::string_view, libinput_config_accel_profile>>({
                    {"adaptive", LIBINPUT_CONFIG_ACCEL_PROFILE_ADAPTIVE},
                    {"flat", LIBINPUT_CONFIG_ACCEL_PROFILE_FLAT},
                });

            void parse_mouse(MouseConfig& mouse, const kdl::Node& mouse_node) const {
                for (const auto& child : mouse_node.children) {
                    const std::string_view name = child.name;
                    if (iequals(name, "off")) {
                        parse_off(child, mouse.enabled);
                    } else if (iequals(name, "natural-scroll")) {
                        parse_bool(child, mouse.natural_scroll);
                    } else if (iequals(name, "accel-speed")) {
                        parse_accel_speed(child, mouse.accel_speed);
                    } else if (iequals(name, "accel-profile")) {
                        parse_enum(child, accel_profile_table, mouse.accel_profile);
                    } else {
                        error(child.loc, "unknown mouse setting '{}'", name);
                    }
                }
            }

            void parse_touchpad(TouchpadConfig& touchpad, const kdl::Node& touchpad_node) const {
                for (const auto& child : touchpad_node.children) {
                    const std::string_view name = child.name;
                    if (iequals(name, "off")) {
                        parse_off(child, touchpad.enabled);
                    } else if (iequals(name, "tap-to-click")) {
                        parse_bool(child, touchpad.tap_to_click);
                    } else if (iequals(name, "natural-scroll")) {
                        parse_bool(child, touchpad.natural_scroll);
                    } else if (iequals(name, "disable-while-typing")) {
                        parse_bool(child, touchpad.disable_while_typing);
                    } else if (iequals(name, "disable-while-trackpointing")) {
                        parse_bool(child, touchpad.disable_while_trackpointing);
                    } else if (iequals(name, "accel-speed")) {
                        parse_accel_speed(child, touchpad.accel_speed);
                    } else if (iequals(name, "accel-profile")) {
                        parse_enum(child, accel_profile_table, touchpad.accel_profile);
                    } else {
                        error(child.loc, "unknown touchpad setting '{}'", name);
                    }
                }
            }

            void parse_input(ConfigData& data, const kdl::Node& input_node) const {
                for (const auto& child : input_node.children) {
                    const std::string_view name = child.name;
                    if (iequals(name, "keyboard")) {
                        parse_keyboard(data.keyboard, child);
                    } else if (iequals(name, "mouse")) {
                        parse_mouse(data.mouse, child);
                    } else if (iequals(name, "touchpad")) {
                        parse_touchpad(data.touchpad, child);
                    } else if (iequals(name, "focus-follows-mouse")) {
                        parse_bool(child, data.focus_follows_mouse);
                    } else if (iequals(name, "middle-click-paste")) {
                        parse_bool(child, data.middle_click_paste);
                    } else if (iequals(name, "warp-mouse-to-focus")) {
                        parse_bool(child, data.warp_mouse_to_focus);
                    } else {
                        error(child.loc, "unknown input setting '{}'", name);
                    }
                }
            }

            void parse_output_mode(const kdl::Node& node, std::optional<OutputMode>& out) const {
                if (!node.properties.empty()) {
                    error(node.properties[0].loc, "custom output modes are not supported");
                    return;
                }
                auto str_opt = parse_string(node);
                if (!str_opt) {
                    return;
                }
                const kdl::SourceLoc arg_loc = node.args[0].loc;
                const std::string_view sv = *str_opt;
                const size_t x_pos = sv.find_first_of("xX");
                if (x_pos == std::string_view::npos || x_pos == 0 || x_pos + 1 >= sv.size()) {
                    error(arg_loc, "invalid output mode '{}' (expected WxH or WxH@Hz)", *str_opt);
                    return;
                }

                const std::string_view w_str = sv.substr(0, x_pos);
                const std::string_view rest = sv.substr(x_pos + 1);
                const size_t at_pos = rest.find('@');
                const std::string_view h_str = (at_pos == std::string_view::npos) ? rest : rest.substr(0, at_pos);

                int32_t width = 0;
                int32_t height = 0;
                const auto [w_ptr, w_ec] = std::from_chars(w_str.data(), w_str.data() + w_str.size(), width);
                const auto [h_ptr, h_ec] = std::from_chars(h_str.data(), h_str.data() + h_str.size(), height);
                if (w_ec != std::errc{} || w_ptr != w_str.data() + w_str.size() || width <= 0 || h_ec != std::errc{} ||
                    h_ptr != h_str.data() + h_str.size() || height <= 0) {
                    error(arg_loc, "invalid output mode '{}' (expected positive WxH)", *str_opt);
                    return;
                }

                std::optional<int32_t> refresh_mhz;
                if (at_pos != std::string_view::npos) {
                    const std::string_view hz_str = rest.substr(at_pos + 1);
                    double hz = 0.0;
                    const auto [hz_ptr, hz_ec] = std::from_chars(hz_str.data(), hz_str.data() + hz_str.size(), hz);
                    if (hz_ec != std::errc{} || hz_ptr != hz_str.data() + hz_str.size() || !std::isfinite(hz) ||
                        hz < 1.0 || hz > 10000.0) {
                        error(arg_loc, "invalid refresh rate '{}' in output mode '{}'", hz_str, *str_opt);
                        return;
                    }
                    refresh_mhz = static_cast<int32_t>(std::lround(hz * 1000.0));
                }

                out = OutputMode{.width = width, .height = height, .refresh_mhz = refresh_mhz};
            }

            void parse_output_position(const kdl::Node& node, std::optional<OutputPosition>& out) const {
                if (!node.properties.empty()) {
                    error(node.properties[0].loc, "output position requires two integer arguments (x y)");
                    return;
                }
                if (node.args.size() != 2) {
                    error(node.loc, "output position requires two integer arguments (x y)");
                    return;
                }
                const auto x = node.args[0].as_int();
                if (!x) {
                    error(node.args[0].loc, "output position requires two integer arguments (x y)");
                    return;
                }
                const auto y = node.args[1].as_int();
                if (!y) {
                    error(node.args[1].loc, "output position requires two integer arguments (x y)");
                    return;
                }
                constexpr auto min_val = static_cast<int64_t>(std::numeric_limits<int32_t>::min());
                constexpr auto max_val = static_cast<int64_t>(std::numeric_limits<int32_t>::max());
                if (*x < min_val || *x > max_val) {
                    error(node.args[0].loc, "output position out of range");
                    return;
                }
                if (*y < min_val || *y > max_val) {
                    error(node.args[1].loc, "output position out of range");
                    return;
                }
                out = OutputPosition{.x = static_cast<int32_t>(*x), .y = static_cast<int32_t>(*y)};
            }

            void parse_output(std::vector<OutputConfig>& outputs, const kdl::Node& output_node) const {
                auto name_opt = parse_string(output_node);
                if (!name_opt || name_opt->empty()) {
                    if (name_opt) {
                        error(output_node.args[0].loc, "output requires a non-empty name");
                    }
                    return;
                }

                OutputConfig cfg;
                cfg.name = std::move(*name_opt);
                for (const auto& child : output_node.children) {
                    const std::string_view name = child.name;
                    if (iequals(name, "off")) {
                        parse_off(child, cfg.enabled);
                    } else if (iequals(name, "mode")) {
                        parse_output_mode(child, cfg.mode);
                    } else if (iequals(name, "scale")) {
                        parse_float(child, cfg.scale, 0.1, 10.0);
                    } else if (iequals(name, "transform")) {
                        parse_enum(child, output_transform_table, cfg.transform, "output transform");
                    } else if (iequals(name, "position")) {
                        parse_output_position(child, cfg.position);
                    } else if (iequals(name, "variable-refresh-rate")) {
                        parse_bool(child, cfg.variable_refresh_rate);
                    } else {
                        error(child.loc, "unknown setting '{}' in output '{}'", name, cfg.name);
                    }
                }

                auto it =
                    std::ranges::find_if(outputs, [&](const OutputConfig& c) { return iequals(c.name, cfg.name); });
                if (it != outputs.end()) {
                    *it = std::move(cfg);
                } else {
                    outputs.push_back(std::move(cfg));
                }
            }

            void parse_cursor(CursorConfig& cursor, const kdl::Node& cursor_node) const {
                for (const auto& child : cursor_node.children) {
                    const std::string_view name = child.name;
                    if (iequals(name, "theme")) {
                        parse_string(child, cursor.theme);
                    } else if (iequals(name, "size")) {
                        parse_int(child, cursor.size, 1);
                    } else {
                        error(child.loc, "unknown cursor setting '{}'", name);
                    }
                }
            }

            void parse_gestures(GesturesConfig& gestures, const kdl::Node& gestures_node) const {
                for (const auto& child : gestures_node.children) {
                    const std::string_view name = child.name;
                    if (iequals(name, "workspace-swipe")) {
                        parse_bool(child, gestures.workspace_swipe);
                    } else {
                        error(child.loc, "unknown gestures setting '{}'", name);
                    }
                }
            }

            void parse_gaps(GapsConfig& gaps, const kdl::Node& gaps_node) const {
                for (const auto& child : gaps_node.children) {
                    const std::string_view name = child.name;
                    if (iequals(name, "inner")) {
                        parse_int(child, gaps.inner);
                    } else if (iequals(name, "outer")) {
                        parse_int(child, gaps.outer);
                    } else if (iequals(name, "smart")) {
                        parse_bool(child, gaps.smart);
                    } else {
                        error(child.loc, "unknown gaps setting '{}'", name);
                    }
                }
            }

            void parse_color(const kdl::Node& node, std::array<float, 4>& out) const {
                auto str_opt = parse_string(node);
                if (!str_opt) {
                    return;
                }
                std::string_view str = *str_opt;
                if (iequals(str, "none")) {
                    out = std::array<float, 4>{0.0f, 0.0f, 0.0f, 0.0f};
                    return;
                }
                if (str.starts_with('#')) {
                    str.remove_prefix(1);
                }
                uint32_t val = 0;
                if (str.size() == 6 || str.size() == 8) {
                    const auto [ptr, ec] = std::from_chars(str.data(), str.data() + str.size(), val, 16);
                    if (ec == std::errc{} && ptr == str.data() + str.size()) {
                        if (str.size() == 6) {
                            val = (val << 8) | 0xFF;
                        }
                        const float a = static_cast<float>(val & 0xFF) / 255.0f;
                        out = std::array<float, 4>{
                            (static_cast<float>((val >> 24) & 0xFF) / 255.0f) * a,
                            (static_cast<float>((val >> 16) & 0xFF) / 255.0f) * a,
                            (static_cast<float>((val >> 8) & 0xFF) / 255.0f) * a,
                            a,
                        };
                        return;
                    }
                }
                error(node.args[0].loc, "invalid {} '{}'", node.name, *str_opt);
            }

            void parse_border(BorderConfig& border, const kdl::Node& border_node) const {
                for (const auto& child : border_node.children) {
                    const std::string_view name = child.name;
                    if (iequals(name, "width")) {
                        parse_int(child, border.width);
                    } else if (iequals(name, "active-color")) {
                        parse_color(child, border.active_color);
                    } else if (iequals(name, "inactive-color")) {
                        parse_color(child, border.inactive_color);
                    } else if (iequals(name, "urgent-color")) {
                        parse_color(child, border.urgent_color);
                    } else {
                        error(child.loc, "unknown border setting '{}'", name);
                    }
                }
            }

            static constexpr auto layout_mode_table = std::to_array<std::pair<std::string_view, Layout>>({
                {"dwindle", Layout::Dwindle},
                {"master", Layout::Master},
                {"monocle", Layout::Monocle},
            });

            void parse_layout(LayoutConfig& layout, const kdl::Node& layout_node,
                              std::optional<uint32_t> workspace_id = std::nullopt) const {
                for (const auto& child : layout_node.children) {
                    const std::string_view name = child.name;
                    if (iequals(name, "mode")) {
                        parse_enum(child, layout_mode_table, layout.mode, "layout mode");
                    } else if (iequals(name, "gaps")) {
                        parse_gaps(layout.gaps, child);
                    } else if (iequals(name, "border")) {
                        parse_border(layout.border, child);
                    } else if (workspace_id) {
                        error(child.loc, "unknown setting '{}' in workspace {}", name, *workspace_id);
                    } else {
                        error(child.loc, "unknown layout setting '{}'", name);
                    }
                }
            }

            void parse_workspace(std::vector<WorkspaceConfig>& workspaces, const LayoutConfig& default_layout,
                                 const kdl::Node& workspace_node) const {
                uint32_t id = 0;
                if (!parse_int(workspace_node, id, 1)) {
                    return;
                }

                auto it = std::ranges::find_if(workspaces, [id](const WorkspaceConfig& ws) { return ws.id == id; });
                LayoutConfig& target =
                    (it != workspaces.end())
                        ? it->layout
                        : workspaces.emplace_back(WorkspaceConfig{.id = id, .layout = default_layout}).layout;
                parse_layout(target, workspace_node, id);
            }

            void parse_rounding(RoundingConfig& rounding, const kdl::Node& rounding_node) const {
                for (const auto& child : rounding_node.children) {
                    const std::string_view name = child.name;
                    if (iequals(name, "radius")) {
                        parse_int(child, rounding.radius);
                    } else if (iequals(name, "power")) {
                        parse_float(child, rounding.power, 1.0, 10.0);
                    } else {
                        error(child.loc, "unknown rounding setting '{}'", name);
                    }
                }
            }

            void parse_decoration(DecorationConfig& decoration, const kdl::Node& decoration_node) const {
                for (const auto& child : decoration_node.children) {
                    const std::string_view name = child.name;
                    if (iequals(name, "rounding")) {
                        parse_rounding(decoration.rounding, child);
                    } else {
                        error(child.loc, "unknown decoration setting '{}'", name);
                    }
                }
            }

            void parse_animations(AnimationConfig& animations, const kdl::Node& animations_node) const {
                for (const auto& child : animations_node.children) {
                    const std::string_view name = child.name;
                    if (iequals(name, "off")) {
                        parse_off(child, animations.enabled);
                    } else if (iequals(name, "slowdown")) {
                        parse_double(child, animations.slowdown, 0.001, 100.0);
                    } else {
                        error(child.loc, "unknown animations setting '{}'", name);
                    }
                }
            }

            void parse_environment(std::vector<EnvironmentVariable>& environment,
                                   const kdl::Node& environment_node) const {
                for (const auto& child : environment_node.children) {
                    const std::string_view name = child.name;
                    if (name.empty() || name.contains('=')) {
                        error(child.loc, "invalid environment variable name '{}'", name);
                        continue;
                    }

                    std::optional<std::string> value;
                    if (!child.args.empty() && !child.args[0].is_null()) {
                        value = parse_string(child);
                        if (!value) {
                            continue;
                        }
                    }

                    auto it = std::ranges::find_if(environment,
                                                   [name](const EnvironmentVariable& var) { return var.name == name; });
                    if (it != environment.end()) {
                        it->value = std::move(value);
                    } else {
                        environment.push_back(
                            EnvironmentVariable{.name = std::string(name), .value = std::move(value)});
                    }
                }
            }

            void parse_autostart(std::vector<Action>& autostart, const kdl::Node& autostart_node) const {
                for (const auto& action_node : autostart_node.children) {
                    const size_t errors_before = errors.size();
                    auto action_opt = parse_action(action_node);
                    if (!action_opt) {
                        if (errors.size() == errors_before) {
                            error(action_node.loc, "unknown action '{}' in autostart", action_node.name);
                        }
                        continue;
                    }

                    autostart.push_back(std::move(*action_opt));
                }
            }
        };

    }

    std::expected<ParseResult, ConfigError> parse(std::string_view content, uint32_t mod_key) {
        auto doc = kdl::parse(content);
        if (!doc) {
            return std::unexpected(ConfigError{.loc = doc.error().loc, .message = std::move(doc.error().message)});
        }

        ParseResult result;
        const SchemaParser parser{result.errors};
        std::vector<const kdl::Node*> workspace_nodes;
        for (const auto& node : doc->nodes) {
            const std::string_view name = node.name;
            if (iequals(name, "autostart")) {
                parser.parse_autostart(result.data.autostart, node);
            } else if (iequals(name, "input")) {
                parser.parse_input(result.data, node);
            } else if (iequals(name, "output")) {
                parser.parse_output(result.data.outputs, node);
            } else if (iequals(name, "gestures")) {
                parser.parse_gestures(result.data.gestures, node);
            } else if (iequals(name, "cursor")) {
                parser.parse_cursor(result.data.cursor, node);
            } else if (iequals(name, "layout")) {
                parser.parse_layout(result.data.layout, node);
            } else if (iequals(name, "workspace")) {
                workspace_nodes.push_back(&node);
            } else if (iequals(name, "decoration")) {
                parser.parse_decoration(result.data.decoration, node);
            } else if (iequals(name, "animations")) {
                parser.parse_animations(result.data.animations, node);
            } else if (iequals(name, "environment")) {
                parser.parse_environment(result.data.environment, node);
            } else if (iequals(name, "binds")) {
                parser.parse_binds(result.data.keybinds, node, mod_key);
            } else {
                parser.error(node.loc, "unknown section '{}'", name);
            }
        }
        if (!workspace_nodes.empty()) {
            for (const kdl::Node* ws_node : workspace_nodes) {
                parser.parse_workspace(result.data.workspaces, result.data.layout, *ws_node);
            }
            std::ranges::stable_sort(result.errors, [](const ConfigError& a, const ConfigError& b) {
                if (a.loc.has_value() != b.loc.has_value()) {
                    return a.loc.has_value();
                }
                if (!a.loc) {
                    return false;
                }
                return (a.loc->line != b.loc->line) ? (a.loc->line < b.loc->line) : (a.loc->column < b.loc->column);
            });
        }
        return result;
    }

}
