#include "env.hpp"
#include "frost/config.hpp"

#include <gtest/gtest.h>
#include <wayland-server-core.h>
#include <xkbcommon/xkbcommon-keysyms.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unistd.h>
#include <variant>
#include <vector>

namespace frost {

    namespace {

        std::atomic<uint64_t> g_temp_counter{0};

        class ConfigTest : public ::testing::Test {
        protected:
            void SetUp() override {
                const uint64_t id = g_temp_counter.fetch_add(1, std::memory_order_relaxed);
                m_dir = std::filesystem::temp_directory_path() /
                        ("frost-config-test-" + std::to_string(getpid()) + "-" + std::to_string(id));
                std::filesystem::create_directories(m_dir);
            }

            void TearDown() override {
                std::error_code ec;
                std::filesystem::remove_all(m_dir, ec);
            }

            std::filesystem::path write_config(std::string_view content, std::string_view filename = "config.kdl") {
                const auto path = m_dir / filename;
                std::ofstream out(path, std::ios::binary | std::ios::trunc);
                out.write(content.data(), static_cast<std::streamsize>(content.size()));
                out.flush();
                EXPECT_TRUE(out.good());
                return path;
            }

            std::filesystem::path m_dir;
        };

        wlr_output make_test_output(char* name, char* make = nullptr, char* model = nullptr, char* serial = nullptr) {
            wlr_output out;
            std::memset(&out, 0, sizeof(out));
            out.name = name;
            out.make = make;
            out.model = model;
            out.serial = serial;
            return out;
        }

        const Keybind* find_bind(std::span<const Keybind> binds, uint32_t modifiers, xkb_keysym_t keysym) {
            for (const auto& bind : binds) {
                if (bind.modifiers == modifiers && bind.keysym == keysym) {
                    return &bind;
                }
            }
            return nullptr;
        }

        TEST_F(ConfigTest, EmptyConfigUsesStructDefaults) {
            const auto path = write_config("");
            const Config cfg(nullptr, path);

            EXPECT_TRUE(cfg.middle_click_paste());
            EXPECT_EQ(cfg.keyboard().repeat_rate, 25);
            EXPECT_EQ(cfg.keyboard().repeat_delay, 600);
            EXPECT_FALSE(cfg.keyboard().numlock);
            EXPECT_TRUE(cfg.mouse().enabled);
            EXPECT_FALSE(cfg.mouse().natural_scroll);
            EXPECT_FALSE(cfg.mouse().accel_speed.has_value());
            EXPECT_FALSE(cfg.mouse().accel_profile.has_value());
            EXPECT_TRUE(cfg.touchpad().enabled);
            EXPECT_FALSE(cfg.touchpad().tap_to_click);
            EXPECT_FALSE(cfg.touchpad().natural_scroll);
            EXPECT_FALSE(cfg.touchpad().disable_while_typing.has_value());
            EXPECT_FALSE(cfg.touchpad().disable_while_trackpointing.has_value());
            EXPECT_FALSE(cfg.touchpad().accel_speed.has_value());
            EXPECT_FALSE(cfg.touchpad().accel_profile.has_value());
            EXPECT_FALSE(cfg.gestures().workspace_swipe);
            EXPECT_EQ(cfg.cursor().size, 24U);
            EXPECT_EQ(cfg.layout().mode, Layout::Dwindle);
            EXPECT_EQ(cfg.layout().gaps.inner, 0);
            EXPECT_EQ(cfg.layout().gaps.outer, 0);
            EXPECT_FALSE(cfg.layout().gaps.smart);
            EXPECT_EQ(cfg.layout().border.width, 0);
            EXPECT_EQ(cfg.decoration().rounding.radius, 0);
            EXPECT_FLOAT_EQ(cfg.decoration().rounding.power, 2.0f);
            EXPECT_TRUE(cfg.animations().enabled);
            EXPECT_DOUBLE_EQ(cfg.animations().slowdown, 1.0);
            EXPECT_TRUE(cfg.environment().empty());
            EXPECT_TRUE(cfg.autostart().empty());
            EXPECT_TRUE(cfg.keybinds().empty());
        }

        TEST_F(ConfigTest, MissingCustomPathFallsBackToBuiltInDefaults) {
            const auto missing = m_dir / "does-not-exist.kdl";
            const Config cfg(nullptr, missing);

            EXPECT_FALSE(cfg.keybinds().empty());
            EXPECT_FALSE(std::filesystem::exists(missing));
        }

        TEST_F(ConfigTest, ParsesInputLayoutDecorationAnimationsCursorGestures) {
            const auto path = write_config(R"(
                input {
                    middle-click-paste #false
                    keyboard {
                        repeat-rate 40
                        repeat-delay 250
                        numlock
                        layout "us,de"
                        variant ",nodeadkeys"
                        options "ctrl:nocaps"
                        model "pc105"
                        rules "evdev"
                    }
                    mouse {
                        off
                        natural-scroll
                        accel-speed 0.5
                        accel-profile "flat"
                    }
                    touchpad {
                        off #true
                        tap-to-click
                        natural-scroll #true
                        disable-while-typing
                        disable-while-trackpointing #false
                        accel-speed -0.25
                        accel-profile "adaptive"
                    }
                }
                gestures {
                    workspace-swipe
                }
                cursor {
                    theme "Adwaita"
                    size 32
                }
                layout {
                    mode "master"
                    gaps {
                        inner 8
                        outer 12
                        smart
                    }
                    border {
                        width 3
                        active-color "#336699"
                        inactive-color "#ff800080"
                        urgent-color "none"
                    }
                }
                decoration {
                    rounding {
                        radius 10
                        power 3.5
                    }
                }
                animations {
                    off
                    slowdown 2.5
                }
            )");

            const Config cfg(nullptr, path);

            EXPECT_FALSE(cfg.middle_click_paste());

            EXPECT_EQ(cfg.keyboard().repeat_rate, 40);
            EXPECT_EQ(cfg.keyboard().repeat_delay, 250);
            EXPECT_TRUE(cfg.keyboard().numlock);
            EXPECT_EQ(cfg.keyboard().layout, "us,de");
            EXPECT_EQ(cfg.keyboard().variant, ",nodeadkeys");
            EXPECT_EQ(cfg.keyboard().options, "ctrl:nocaps");
            EXPECT_EQ(cfg.keyboard().model, "pc105");
            EXPECT_EQ(cfg.keyboard().rules, "evdev");

            EXPECT_FALSE(cfg.mouse().enabled);
            EXPECT_TRUE(cfg.mouse().natural_scroll);
            EXPECT_EQ(cfg.mouse().accel_speed, std::optional<double>{0.5});
            EXPECT_EQ(cfg.mouse().accel_profile,
                      std::optional<libinput_config_accel_profile>{LIBINPUT_CONFIG_ACCEL_PROFILE_FLAT});

            EXPECT_FALSE(cfg.touchpad().enabled);
            EXPECT_TRUE(cfg.touchpad().tap_to_click);
            EXPECT_TRUE(cfg.touchpad().natural_scroll);
            EXPECT_EQ(cfg.touchpad().disable_while_typing, std::optional<bool>{true});
            EXPECT_EQ(cfg.touchpad().disable_while_trackpointing, std::optional<bool>{false});
            EXPECT_EQ(cfg.touchpad().accel_speed, std::optional<double>{-0.25});
            EXPECT_EQ(cfg.touchpad().accel_profile,
                      std::optional<libinput_config_accel_profile>{LIBINPUT_CONFIG_ACCEL_PROFILE_ADAPTIVE});

            EXPECT_TRUE(cfg.gestures().workspace_swipe);
            EXPECT_EQ(cfg.cursor().theme, "Adwaita");
            EXPECT_EQ(cfg.cursor().size, 32U);

            EXPECT_EQ(cfg.layout().mode, Layout::Master);
            EXPECT_EQ(cfg.layout().gaps.inner, 8);
            EXPECT_EQ(cfg.layout().gaps.outer, 12);
            EXPECT_TRUE(cfg.layout().gaps.smart);
            EXPECT_EQ(cfg.layout().border.width, 3);

            EXPECT_NEAR(cfg.layout().border.active_color[0], 0x33 / 255.0f, 1e-5f);
            EXPECT_NEAR(cfg.layout().border.active_color[1], 0x66 / 255.0f, 1e-5f);
            EXPECT_NEAR(cfg.layout().border.active_color[2], 0x99 / 255.0f, 1e-5f);
            EXPECT_FLOAT_EQ(cfg.layout().border.active_color[3], 1.0f);

            const float expected_alpha = 0x80 / 255.0f;
            EXPECT_NEAR(cfg.layout().border.inactive_color[0], 1.0f * expected_alpha, 1e-5f);
            EXPECT_NEAR(cfg.layout().border.inactive_color[1], (0x80 / 255.0f) * expected_alpha, 1e-5f);
            EXPECT_FLOAT_EQ(cfg.layout().border.inactive_color[2], 0.0f);
            EXPECT_NEAR(cfg.layout().border.inactive_color[3], expected_alpha, 1e-5f);

            EXPECT_EQ(cfg.layout().border.urgent_color, (std::array<float, 4>{0.0f, 0.0f, 0.0f, 0.0f}));

            EXPECT_EQ(cfg.decoration().rounding.radius, 10);
            EXPECT_FLOAT_EQ(cfg.decoration().rounding.power, 3.5f);

            EXPECT_FALSE(cfg.animations().enabled);
            EXPECT_DOUBLE_EQ(cfg.animations().slowdown, 2.5);
        }

        TEST_F(ConfigTest, SupportsKdlV1Fallback) {
            const auto path = write_config(R"(
                animations {
                    off false
                }
                input {
                    middle-click-paste false
                    mouse {
                        off true
                        off false
                    }
                    touchpad {
                        off true
                        off false
                        disable-while-typing false
                        disable-while-trackpointing true
                    }
                }
            )");

            const Config cfg(nullptr, path);
            EXPECT_TRUE(cfg.animations().enabled);
            EXPECT_FALSE(cfg.middle_click_paste());
            EXPECT_TRUE(cfg.mouse().enabled);
            EXPECT_TRUE(cfg.touchpad().enabled);
            EXPECT_EQ(cfg.touchpad().disable_while_typing, std::optional<bool>{false});
            EXPECT_EQ(cfg.touchpad().disable_while_trackpointing, std::optional<bool>{true});
        }

        TEST_F(ConfigTest, ParsesOutputsModesOverridesAndMatching) {
            const auto path = write_config(R"(
                output "DP-1" {
                    mode "1920x1080@60"
                    scale 1.0
                }
                output "dp-1" {
                    mode "2560x1440@143.998"
                    scale 1.5
                    transform "90"
                    position 1920 -100
                }
                output "Acme UltraWide SN123" {
                    off
                }
                output "HDMI-1" {
                    mode "3840x2160"
                }
                output "BAD-MODE" {
                    mode "1920x1080@60" custom=#true
                    position 1.5 2
                }
            )");

            const Config cfg(nullptr, path);

            EXPECT_EQ(cfg.output_config(nullptr), nullptr);

            char dp1_name[] = "DP-1";
            const wlr_output dp1 = make_test_output(dp1_name);
            const OutputConfig* dp1_cfg = cfg.output_config(&dp1);
            ASSERT_NE(dp1_cfg, nullptr);
            EXPECT_TRUE(dp1_cfg->enabled);
            EXPECT_EQ(dp1_cfg->mode,
                      (std::optional<OutputMode>{OutputMode{.width = 2560, .height = 1440, .refresh_mhz = 143998}}));
            EXPECT_FLOAT_EQ(dp1_cfg->scale, 1.5f);
            EXPECT_EQ(dp1_cfg->transform, WL_OUTPUT_TRANSFORM_90);
            EXPECT_EQ(dp1_cfg->position, (std::optional<OutputPosition>{OutputPosition{.x = 1920, .y = -100}}));

            char unknown_name[] = "DP-9";
            char make[] = "Acme";
            char model[] = "UltraWide";
            char serial[] = "SN123";
            wlr_output desc_out = make_test_output(unknown_name, make, model, serial);
            const OutputConfig* desc_cfg = cfg.output_config(&desc_out);
            ASSERT_NE(desc_cfg, nullptr);
            EXPECT_FALSE(desc_cfg->enabled);

            desc_out.name = dp1_name;
            const OutputConfig* precedence_cfg = cfg.output_config(&desc_out);
            ASSERT_NE(precedence_cfg, nullptr);
            EXPECT_TRUE(precedence_cfg->enabled);

            char hdmi_name[] = "HDMI-1";
            const wlr_output hdmi = make_test_output(hdmi_name);
            const OutputConfig* hdmi_cfg = cfg.output_config(&hdmi);
            ASSERT_NE(hdmi_cfg, nullptr);
            EXPECT_EQ(hdmi_cfg->mode, (std::optional<OutputMode>{
                                          OutputMode{.width = 3840, .height = 2160, .refresh_mhz = std::nullopt}}));

            char bad_name[] = "BAD-MODE";
            const wlr_output bad = make_test_output(bad_name);
            const OutputConfig* bad_cfg = cfg.output_config(&bad);
            ASSERT_NE(bad_cfg, nullptr);
            EXPECT_FALSE(bad_cfg->mode.has_value());
            EXPECT_FALSE(bad_cfg->position.has_value());
        }

        TEST_F(ConfigTest, ParsesKeybindsDuplicateOverridesAndCustomModKey) {
            const auto path = write_config(R"(
                binds {
                    Mod+Q { close-window; }
                    Super+Q { quit; }
                    Alt+Return "repeat" "locked" {
                        spawn "foot" "-e" "sh"
                        focus-workspace 3
                    }
                    Mod+Shift+Left { swap-window "left"; }
                    Ctrl+E { quit "skip-confirmation"; }
                    Mod+W {
                        spawn-sh "echo hi"
                        move-window-to-workspace 2
                    }
                    Invalid+Combo+Extra { close-window; }
                }
            )");

            const Config cfg(nullptr, path, WLR_MODIFIER_LOGO);
            EXPECT_EQ(cfg.keybinds().size(), 5U);

            const Keybind* mod_q = find_bind(cfg.keybinds(), WLR_MODIFIER_LOGO, XKB_KEY_q);
            ASSERT_NE(mod_q, nullptr);
            ASSERT_EQ(mod_q->actions.size(), 1U);
            ASSERT_TRUE(std::holds_alternative<action::Quit>(mod_q->actions[0]));
            EXPECT_FALSE(std::get<action::Quit>(mod_q->actions[0]).skip_confirmation);

            const Keybind* alt_ret = find_bind(cfg.keybinds(), WLR_MODIFIER_ALT, XKB_KEY_Return);
            ASSERT_NE(alt_ret, nullptr);
            EXPECT_TRUE(alt_ret->repeat);
            EXPECT_TRUE(alt_ret->locked);
            ASSERT_EQ(alt_ret->actions.size(), 2U);
            ASSERT_TRUE(std::holds_alternative<action::Spawn>(alt_ret->actions[0]));
            const auto& spawn = std::get<action::Spawn>(alt_ret->actions[0]);
            EXPECT_EQ(spawn.program, "foot");
            EXPECT_EQ(spawn.args, (std::vector<std::string>{"-e", "sh"}));
            ASSERT_TRUE(std::holds_alternative<action::FocusWorkspace>(alt_ret->actions[1]));
            EXPECT_EQ(std::get<action::FocusWorkspace>(alt_ret->actions[1]).workspace, 3U);

            const Keybind* mod_shift_left =
                find_bind(cfg.keybinds(), WLR_MODIFIER_LOGO | WLR_MODIFIER_SHIFT, XKB_KEY_Left);
            ASSERT_NE(mod_shift_left, nullptr);
            ASSERT_EQ(mod_shift_left->actions.size(), 1U);
            ASSERT_TRUE(std::holds_alternative<action::SwapWindow>(mod_shift_left->actions[0]));
            EXPECT_EQ(std::get<action::SwapWindow>(mod_shift_left->actions[0]).direction, Direction::Left);

            const Keybind* ctrl_e = find_bind(cfg.keybinds(), WLR_MODIFIER_CTRL, XKB_KEY_e);
            ASSERT_NE(ctrl_e, nullptr);
            ASSERT_EQ(ctrl_e->actions.size(), 1U);
            ASSERT_TRUE(std::holds_alternative<action::Quit>(ctrl_e->actions[0]));
            EXPECT_TRUE(std::get<action::Quit>(ctrl_e->actions[0]).skip_confirmation);

            const Keybind* mod_w = find_bind(cfg.keybinds(), WLR_MODIFIER_LOGO, XKB_KEY_w);
            ASSERT_NE(mod_w, nullptr);
            ASSERT_EQ(mod_w->actions.size(), 2U);
            ASSERT_TRUE(std::holds_alternative<action::Spawn>(mod_w->actions[0]));
            const auto& spawn_sh = std::get<action::Spawn>(mod_w->actions[0]);
            EXPECT_EQ(spawn_sh.program, "/bin/sh");
            EXPECT_EQ(spawn_sh.args, (std::vector<std::string>{"-c", "echo hi"}));
            ASSERT_TRUE(std::holds_alternative<action::MoveToWorkspace>(mod_w->actions[1]));
            EXPECT_EQ(std::get<action::MoveToWorkspace>(mod_w->actions[1]).workspace, 2U);

            const Config alt_cfg(nullptr, path, WLR_MODIFIER_ALT);
            EXPECT_NE(find_bind(alt_cfg.keybinds(), WLR_MODIFIER_ALT, XKB_KEY_q), nullptr);
            EXPECT_NE(find_bind(alt_cfg.keybinds(), WLR_MODIFIER_LOGO, XKB_KEY_q), nullptr);
        }

        TEST_F(ConfigTest, ParsesEnvironmentOverridesAndUnsets) {
            const auto path = write_config(R"(
                environment {
                    FOO "first"
                    BAR "value"
                    FOO "second"
                    UNSET #null
                    EMPTY
                    "BAD=NAME" "ignored"
                }
            )");

            const Config cfg(nullptr, path);
            ASSERT_EQ(cfg.environment().size(), 4U);
            EXPECT_EQ(cfg.environment()[0].name, "FOO");
            EXPECT_EQ(cfg.environment()[0].value, std::optional<std::string>{"second"});
            EXPECT_EQ(cfg.environment()[1].name, "BAR");
            EXPECT_EQ(cfg.environment()[1].value, std::optional<std::string>{"value"});
            EXPECT_EQ(cfg.environment()[2].name, "UNSET");
            EXPECT_FALSE(cfg.environment()[2].value.has_value());
            EXPECT_EQ(cfg.environment()[3].name, "EMPTY");
            EXPECT_FALSE(cfg.environment()[3].value.has_value());
        }

        TEST_F(ConfigTest, ParsesAutostartActions) {
            const auto path = write_config(R"(
                autostart {
                    spawn "waybar" "--bar" "top"
                    spawn-sh "notify-send ready"
                }
            )");

            const Config cfg(nullptr, path);
            ASSERT_EQ(cfg.autostart().size(), 2U);
            ASSERT_TRUE(std::holds_alternative<action::Spawn>(cfg.autostart()[0]));
            EXPECT_EQ(std::get<action::Spawn>(cfg.autostart()[0]).program, "waybar");
            EXPECT_EQ(std::get<action::Spawn>(cfg.autostart()[0]).args, (std::vector<std::string>{"--bar", "top"}));
            ASSERT_TRUE(std::holds_alternative<action::Spawn>(cfg.autostart()[1]));
            EXPECT_EQ(std::get<action::Spawn>(cfg.autostart()[1]).program, "/bin/sh");
            EXPECT_EQ(std::get<action::Spawn>(cfg.autostart()[1]).args,
                      (std::vector<std::string>{"-c", "notify-send ready"}));
        }

        TEST_F(ConfigTest, ReloadUpdatesValidConfigAndPreservesPreviousOnError) {
            const auto path = write_config(R"(
                layout {
                    mode "master"
                    gaps { inner 4; }
                }
            )");

            Config cfg(nullptr, path);
            int reload_count = 0;
            cfg.set_on_reload([&] { ++reload_count; });

            EXPECT_EQ(cfg.layout().mode, Layout::Master);
            EXPECT_EQ(cfg.layout().gaps.inner, 4);

            write_config("layout { unclosed");
            EXPECT_FALSE(cfg.reload());
            EXPECT_EQ(reload_count, 0);
            EXPECT_EQ(cfg.layout().mode, Layout::Master);
            EXPECT_EQ(cfg.layout().gaps.inner, 4);

            write_config(R"(
                layout {
                    mode "monocle"
                    gaps { inner 16; }
                }
            )");
            EXPECT_TRUE(cfg.reload());
            EXPECT_EQ(reload_count, 1);
            EXPECT_EQ(cfg.layout().mode, Layout::Monocle);
            EXPECT_EQ(cfg.layout().gaps.inner, 16);
        }

        TEST_F(ConfigTest, InotifyWatcherReloadsOnInPlaceWriteAndAtomicRename) {
            const std::unique_ptr<wl_event_loop, decltype(&wl_event_loop_destroy)> loop(wl_event_loop_create(),
                                                                                        &wl_event_loop_destroy);
            ASSERT_NE(loop, nullptr);

            const auto path = write_config("layout { gaps { inner 2; } }");
            Config cfg(loop.get(), path);
            int reload_count = 0;
            cfg.set_on_reload([&] { ++reload_count; });

            write_config("layout { gaps { inner 10; } }");
            wl_event_loop_dispatch(loop.get(), 100);
            EXPECT_EQ(reload_count, 1);
            EXPECT_EQ(cfg.layout().gaps.inner, 10);

            const auto tmp = write_config("layout { gaps { inner 20; } }", "config.kdl.tmp");
            std::filesystem::rename(tmp, path);
            wl_event_loop_dispatch(loop.get(), 100);
            EXPECT_EQ(reload_count, 2);
            EXPECT_EQ(cfg.layout().gaps.inner, 20);
        }

        TEST_F(ConfigTest, RejectsOutOfRangeAndInvalidValues) {
            const auto path = write_config(R"(
                input {
                    keyboard {
                        repeat-rate -5
                        repeat-delay 0
                    }
                    mouse {
                        off "invalid"
                        accel-speed 1.5
                        accel-profile "bogus"
                    }
                    touchpad {
                        off 123
                        disable-while-typing "yes"
                        disable-while-trackpointing 1
                        accel-speed -2.0
                        accel-profile "unknown"
                    }
                }
                cursor {
                    size 0
                }
                layout {
                    mode "grid"
                    gaps {
                        inner -3
                        outer -4
                    }
                    border {
                        width -2
                        active-color "#12345"
                        inactive-color "not-a-color"
                        urgent-color "#12345g"
                    }
                }
                decoration {
                    rounding {
                        radius -1
                        power 0.5
                    }
                }
                animations {
                    slowdown 0.0
                }
                output "DP-1" {
                    scale 20.0
                    transform "invalid"
                    position 3000000000 0
                }
                binds {
                    Mod+H { focus-window "diagonal"; }
                    Mod+J { swap-window "sideways"; }
                    Mod+K { unknown-action; }
                    Mod+1 { focus-workspace 0; }
                    Mod+2 { move-window-to-workspace 0; }
                    Mod+3 { quit "bogus"; }
                }
            )");

            const Config cfg(nullptr, path);
            EXPECT_EQ(cfg.keyboard().repeat_rate, 25);
            EXPECT_EQ(cfg.keyboard().repeat_delay, 600);
            EXPECT_TRUE(cfg.mouse().enabled);
            EXPECT_FALSE(cfg.mouse().accel_speed.has_value());
            EXPECT_FALSE(cfg.mouse().accel_profile.has_value());
            EXPECT_TRUE(cfg.touchpad().enabled);
            EXPECT_FALSE(cfg.touchpad().disable_while_typing.has_value());
            EXPECT_FALSE(cfg.touchpad().disable_while_trackpointing.has_value());
            EXPECT_FALSE(cfg.touchpad().accel_speed.has_value());
            EXPECT_FALSE(cfg.touchpad().accel_profile.has_value());
            EXPECT_EQ(cfg.cursor().size, 24U);
            EXPECT_EQ(cfg.layout().mode, Layout::Dwindle);
            EXPECT_EQ(cfg.layout().gaps.inner, 0);
            EXPECT_EQ(cfg.layout().gaps.outer, 0);
            const BorderConfig default_border{};
            EXPECT_EQ(cfg.layout().border.width, 0);
            EXPECT_EQ(cfg.layout().border.active_color, default_border.active_color);
            EXPECT_EQ(cfg.layout().border.inactive_color, default_border.inactive_color);
            EXPECT_EQ(cfg.layout().border.urgent_color, default_border.urgent_color);
            EXPECT_EQ(cfg.decoration().rounding.radius, 0);
            EXPECT_FLOAT_EQ(cfg.decoration().rounding.power, 2.0f);
            EXPECT_DOUBLE_EQ(cfg.animations().slowdown, 1.0);
            EXPECT_TRUE(cfg.keybinds().empty());

            char dp1_name[] = "DP-1";
            const wlr_output dp1 = make_test_output(dp1_name);
            const OutputConfig* dp1_cfg = cfg.output_config(&dp1);
            ASSERT_NE(dp1_cfg, nullptr);
            EXPECT_FLOAT_EQ(dp1_cfg->scale, 1.0f);
            EXPECT_EQ(dp1_cfg->transform, WL_OUTPUT_TRANSFORM_NORMAL);
            EXPECT_FALSE(dp1_cfg->position.has_value());
        }

        TEST_F(ConfigTest, GeneratesDefaultConfigUnderXdgConfigHome) {
            const std::string xdg_str = m_dir.string();
            const test::ScopedEnv xdg_env("XDG_CONFIG_HOME", xdg_str.c_str());

            const Config cfg(nullptr, std::nullopt);

            const auto expected_path = m_dir / "frost" / "config.kdl";
            ASSERT_TRUE(std::filesystem::exists(expected_path));
            EXPECT_GT(std::filesystem::file_size(expected_path), 0U);
            EXPECT_FALSE(cfg.keybinds().empty());
        }

    }

}
