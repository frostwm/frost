#include "env.hpp"
#include "frost/config.hpp"
#include "frost/config/kdl.hpp"

#include <gtest/gtest.h>
#include <wayland-server-core.h>
#include <xkbcommon/xkbcommon-keysyms.h>

#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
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

        TEST(KdlTest, ParsesEmptyDocumentCommentsAndBom) {
            const auto empty = kdl::parse("");
            ASSERT_TRUE(empty.has_value());
            EXPECT_TRUE(empty->nodes.empty());

            const auto bom_and_comments =
                kdl::parse("\xEF\xBB\xBF // line comment\n /* outer /* inner */ still outer */ \r\n");
            ASSERT_TRUE(bom_and_comments.has_value());
            EXPECT_TRUE(bom_and_comments->nodes.empty());
        }

        TEST(KdlTest, ParsesNodesArgumentsPropertiesChildrenAndLocations) {
            const auto doc = kdl::parse("alpha 1 \"two\" key=3 key = #true {\n"
                                        "    beta (u8)42 \"str\"; gamma\n"
                                        "}\n");
            ASSERT_TRUE(doc.has_value());
            ASSERT_EQ(doc->nodes.size(), 1U);

            const kdl::Node& alpha = doc->nodes[0];
            EXPECT_EQ(alpha.name, "alpha");
            EXPECT_EQ(alpha.loc, (kdl::SourceLoc{.line = 1, .column = 1}));
            ASSERT_EQ(alpha.args.size(), 2U);
            EXPECT_EQ(alpha.args[0].as_int(), std::optional<int64_t>{1});
            EXPECT_EQ(alpha.args[0].loc, (kdl::SourceLoc{.line = 1, .column = 7}));
            EXPECT_EQ(alpha.args[1].as_string(), std::optional<std::string_view>{"two"});
            EXPECT_EQ(alpha.args[1].loc, (kdl::SourceLoc{.line = 1, .column = 9}));

            ASSERT_EQ(alpha.properties.size(), 1U);
            EXPECT_EQ(alpha.properties[0].key, "key");
            EXPECT_EQ(alpha.properties[0].value.as_bool(), std::optional<bool>{true});
            EXPECT_EQ(alpha.properties[0].loc, (kdl::SourceLoc{.line = 1, .column = 21}));

            ASSERT_EQ(alpha.children.size(), 2U);
            EXPECT_EQ(alpha.children[0].name, "beta");
            EXPECT_EQ(alpha.children[0].loc, (kdl::SourceLoc{.line = 2, .column = 5}));
            ASSERT_EQ(alpha.children[0].args.size(), 2U);
            EXPECT_EQ(alpha.children[0].args[0].type_annotation, std::optional<std::string>{"u8"});
            EXPECT_EQ(alpha.children[0].args[0].as_int(), std::optional<int64_t>{42});
            EXPECT_EQ(alpha.children[0].args[0].loc, (kdl::SourceLoc{.line = 2, .column = 10}));
            EXPECT_EQ(alpha.children[1].name, "gamma");
            EXPECT_EQ(alpha.children[1].loc, (kdl::SourceLoc{.line = 2, .column = 24}));
        }

        TEST(KdlTest, ParsesNumbersAndKeywords) {
            const auto doc = kdl::parse(
                "nums 0 -42 +1_000 0x1a_F 0o7_55 0b1010_0101 3.14 -1.5e-2 +2e+3 #true #false #null #inf #-inf #nan "
                "-9223372036854775808 0xabcdef1234567890 0xABCDEF0123456789abcdef 1.23E+1000 1.23E-1000");
            ASSERT_TRUE(doc.has_value());
            ASSERT_EQ(doc->nodes.size(), 1U);
            const auto& args = doc->nodes[0].args;
            ASSERT_EQ(args.size(), 20U);

            EXPECT_EQ(args[0].as_int(), std::optional<int64_t>{0});
            EXPECT_EQ(args[1].as_int(), std::optional<int64_t>{-42});
            EXPECT_EQ(args[2].as_int(), std::optional<int64_t>{1000});
            EXPECT_EQ(args[3].as_int(), std::optional<int64_t>{0x1AF});
            EXPECT_EQ(args[4].as_int(), std::optional<int64_t>{0755});
            EXPECT_EQ(args[5].as_int(), std::optional<int64_t>{0b10100101});
            EXPECT_TRUE(args[6].is_float());
            EXPECT_FALSE(args[6].is_int());
            ASSERT_TRUE(args[6].as_double().has_value());
            EXPECT_DOUBLE_EQ(args[6].as_double().value_or(0.0), 3.14);
            ASSERT_TRUE(args[7].as_double().has_value());
            EXPECT_DOUBLE_EQ(args[7].as_double().value_or(0.0), -0.015);
            ASSERT_TRUE(args[8].as_double().has_value());
            EXPECT_DOUBLE_EQ(args[8].as_double().value_or(0.0), 2000.0);
            EXPECT_EQ(args[9].as_bool(), std::optional<bool>{true});
            EXPECT_EQ(args[10].as_bool(), std::optional<bool>{false});
            EXPECT_TRUE(args[11].is_null());
            const double pos_inf = args[12].as_double().value_or(0.0);
            const double neg_inf = args[13].as_double().value_or(0.0);
            const double nan_val = args[14].as_double().value_or(0.0);
            EXPECT_TRUE(std::isinf(pos_inf) && pos_inf > 0.0);
            EXPECT_TRUE(std::isinf(neg_inf) && neg_inf < 0.0);
            EXPECT_TRUE(std::isnan(nan_val));
            EXPECT_EQ(args[15].as_int(), std::optional<int64_t>{std::numeric_limits<int64_t>::min()});
            EXPECT_TRUE(args[16].is_float());
            EXPECT_DOUBLE_EQ(args[16].as_double().value_or(0.0), 12379813812177893520.0);
            EXPECT_TRUE(args[17].is_float());
            EXPECT_DOUBLE_EQ(args[17].as_double().value_or(0.0), 207698809136909011942886895.0);
            const double huge = args[18].as_double().value_or(0.0);
            const double tiny = args[19].as_double().value_or(1.0);
            EXPECT_TRUE(std::isinf(huge) && huge > 0.0);
            EXPECT_DOUBLE_EQ(tiny, 0.0);
        }

        TEST(KdlTest, ParsesQuotedRawAndMultilineStrings) {
            const auto doc = kdl::parse(R"kdl(
s1 "a\nb\tc\s\"\\\/\u{2603}"
)kdl");
            EXPECT_FALSE(doc.has_value());

            const auto valid = kdl::parse(R"kdl(
s1 "a\nb\tc\s\"\\\u{2603}"
s2 "hello \
    world"
s3 #"raw\n"quote""# ##"raw "#inside#" "##
s4 """
    line1

    line2\s
    """
s5 #"""
    raw1
    \n kept
    """#
s6 """
    """
)kdl");
            ASSERT_TRUE(valid.has_value()) << valid.error().message;
            ASSERT_EQ(valid->nodes.size(), 6U);
            EXPECT_EQ(valid->nodes[0].args[0].as_string(), std::optional<std::string_view>{"a\nb\tc \"\\\xE2\x98\x83"});
            EXPECT_EQ(valid->nodes[1].args[0].as_string(), std::optional<std::string_view>{"hello world"});
            EXPECT_EQ(valid->nodes[2].args[0].as_string(), std::optional<std::string_view>{R"(raw\n"quote")"});
            EXPECT_EQ(valid->nodes[2].args[1].as_string(), std::optional<std::string_view>{R"(raw "#inside#" )"});
            EXPECT_EQ(valid->nodes[3].args[0].as_string(), std::optional<std::string_view>{"line1\n\nline2 "});
            EXPECT_EQ(valid->nodes[4].args[0].as_string(), std::optional<std::string_view>{"raw1\n\\n kept"});
            EXPECT_EQ(valid->nodes[5].args[0].as_string(), std::optional<std::string_view>{""});
        }

        TEST(KdlTest, ParsesSlashdashLineContinuationsAndTypeAnnotations) {
            const auto doc = kdl::parse(R"kdl(
\
/-ignored-node 1 2 {
    nested
}
( \
    mytype \
) \
kept/-"no-space-arg" /- "skipped-arg" \ // continuation comment
    "real-arg"/-skipped=1 real \
    = \
    2/-{ skipped-child } {
    child
    \ // escline in child block
    second
} /- { trailing-skipped }
)kdl");
            ASSERT_TRUE(doc.has_value()) << doc.error().message;
            ASSERT_EQ(doc->nodes.size(), 1U);
            const kdl::Node& node = doc->nodes[0];
            EXPECT_EQ(node.name, "kept");
            EXPECT_EQ(node.type_annotation, std::optional<std::string>{"mytype"});
            ASSERT_EQ(node.args.size(), 1U);
            EXPECT_EQ(node.args[0].as_string(), std::optional<std::string_view>{"real-arg"});
            ASSERT_EQ(node.properties.size(), 1U);
            EXPECT_EQ(node.properties[0].key, "real");
            EXPECT_EQ(node.properties[0].value.as_int(), std::optional<int64_t>{2});
            ASSERT_EQ(node.children.size(), 2U);
            EXPECT_EQ(node.children[0].name, "child");
            EXPECT_EQ(node.children[1].name, "second");

            const auto vt_nodes = kdl::parse("first\x0Bsecond\n");
            ASSERT_TRUE(vt_nodes.has_value());
            ASSERT_EQ(vt_nodes->nodes.size(), 2U);
            EXPECT_EQ(vt_nodes->nodes[0].name, "first");
            EXPECT_EQ(vt_nodes->nodes[1].name, "second");
        }

        TEST(KdlTest, ReportsAccurateLocationsForSyntaxAndV1KeywordErrors) {
            const auto v1_bool = kdl::parse("animations {\n    off false\n}\n");
            ASSERT_FALSE(v1_bool.has_value());
            EXPECT_EQ(v1_bool.error().loc, (kdl::SourceLoc{.line = 2, .column = 9}));
            EXPECT_NE(v1_bool.error().message.find("#false"), std::string::npos);

            const auto stray_brace = kdl::parse("a 1\n}\n");
            ASSERT_FALSE(stray_brace.has_value());
            EXPECT_EQ(stray_brace.error().loc, (kdl::SourceLoc{.line = 2, .column = 1}));

            const auto unclosed = kdl::parse("a {\n    b 1\n");
            ASSERT_FALSE(unclosed.has_value());
            EXPECT_EQ(unclosed.error().loc, (kdl::SourceLoc{.line = 1, .column = 3}));

            const auto bad_num = kdl::parse("a .5\n");
            ASSERT_FALSE(bad_num.has_value());
            EXPECT_EQ(bad_num.error().loc, (kdl::SourceLoc{.line = 1, .column = 3}));

            const auto bad_utf8 = kdl::parse("a \"\xFF\"");
            ASSERT_FALSE(bad_utf8.has_value());
            EXPECT_EQ(bad_utf8.error().loc, (kdl::SourceLoc{.line = 1, .column = 4}));

            const auto bad_ctrl = kdl::parse("a\x01");
            ASSERT_FALSE(bad_ctrl.has_value());
            EXPECT_EQ(bad_ctrl.error().loc, (kdl::SourceLoc{.line = 1, .column = 2}));

            const auto bad_dedent = kdl::parse("a \"\"\"\n  x\n    \"\"\"");
            ASSERT_FALSE(bad_dedent.has_value());

            const auto dup_children = kdl::parse("a { b } { c }");
            ASSERT_FALSE(dup_children.has_value());

            const auto trailing_arg = kdl::parse("a { b } 1");
            ASSERT_FALSE(trailing_arg.has_value());

            const auto slashed_child_before_arg = kdl::parse("a /- { b } 1");
            ASSERT_FALSE(slashed_child_before_arg.has_value());

            const auto slashed_child_before_slashed_arg = kdl::parse("a /- { b } /- 1");
            ASSERT_FALSE(slashed_child_before_slashed_arg.has_value());

            const auto standalone_semi = kdl::parse(";");
            ASSERT_FALSE(standalone_semi.has_value());
            EXPECT_EQ(standalone_semi.error().loc, (kdl::SourceLoc{.line = 1, .column = 1}));

            const auto missing_prop_val = kdl::parse("a key=\n");
            ASSERT_FALSE(missing_prop_val.has_value());
            EXPECT_EQ(missing_prop_val.error().loc, (kdl::SourceLoc{.line = 1, .column = 7}));
            EXPECT_EQ(missing_prop_val.error().message, "unexpected newline");

            const auto dangling_sd_semi = kdl::parse("/- ;");
            ASSERT_FALSE(dangling_sd_semi.has_value());
            EXPECT_EQ(dangling_sd_semi.error().loc, (kdl::SourceLoc{.line = 1, .column = 1}));

            std::string deeply_nested;
            for (int i = 0; i < 140; ++i) {
                deeply_nested.append("n { ");
            }
            for (int i = 0; i < 140; ++i) {
                deeply_nested.append("} ");
            }
            const auto too_deep = kdl::parse(deeply_nested);
            ASSERT_FALSE(too_deep.has_value());
        }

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

            EXPECT_FALSE(cfg.focus_follows_mouse());
            EXPECT_TRUE(cfg.middle_click_paste());
            EXPECT_FALSE(cfg.warp_mouse_to_focus());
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
                    focus-follows-mouse
                    middle-click-paste #false
                    warp-mouse-to-focus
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

            EXPECT_TRUE(cfg.focus_follows_mouse());
            EXPECT_FALSE(cfg.middle_click_paste());
            EXPECT_TRUE(cfg.warp_mouse_to_focus());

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

        TEST_F(ConfigTest, RejectsKdlV1BareBooleansWithLineAndColumn) {
            const auto path = write_config("animations {\n    off false\n}\n");

            const Config cfg(nullptr, path);
            EXPECT_FALSE(cfg.keybinds().empty());
            ASSERT_TRUE(cfg.has_errors());
            ASSERT_EQ(cfg.errors().size(), 1U);
            EXPECT_EQ(cfg.errors()[0].loc, (std::optional<kdl::SourceLoc>{kdl::SourceLoc{.line = 2, .column = 9}}));
            EXPECT_NE(cfg.errors()[0].message.find("#false"), std::string::npos);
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
                    variable-refresh-rate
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
            EXPECT_TRUE(dp1_cfg->variable_refresh_rate);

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
            EXPECT_FALSE(hdmi_cfg->variable_refresh_rate);

            char bad_name[] = "BAD-MODE";
            const wlr_output bad = make_test_output(bad_name);
            const OutputConfig* bad_cfg = cfg.output_config(&bad);
            ASSERT_NE(bad_cfg, nullptr);
            EXPECT_FALSE(bad_cfg->mode.has_value());
            EXPECT_FALSE(bad_cfg->position.has_value());
        }

        TEST_F(ConfigTest, ParsesPerWorkspaceLayoutOverridesAndInheritsDefaults) {
            const auto path = write_config(R"(
                workspace 2 {
                    mode "monocle"
                    gaps {
                        inner 0
                    }
                }
                layout {
                    mode "master"
                    gaps {
                        inner 12
                        outer 20
                        smart
                    }
                    border {
                        width 4
                        active-color "#112233"
                    }
                }
                workspace 2 {
                    border {
                        width 0
                    }
                }
                workspace 3 {
                    mode "dwindle"
                    gaps {
                        smart #false
                    }
                }
            )");

            const Config cfg(nullptr, path);
            EXPECT_FALSE(cfg.has_errors());

            EXPECT_EQ(cfg.layout().mode, Layout::Master);
            EXPECT_EQ(cfg.layout(1).mode, Layout::Master);
            EXPECT_EQ(cfg.layout(1).gaps.inner, 12);
            EXPECT_EQ(cfg.layout(1).gaps.outer, 20);
            EXPECT_TRUE(cfg.layout(1).gaps.smart);
            EXPECT_EQ(cfg.layout(1).border.width, 4);

            EXPECT_EQ(cfg.layout(2).mode, Layout::Monocle);
            EXPECT_EQ(cfg.layout(2).gaps.inner, 0);
            EXPECT_EQ(cfg.layout(2).gaps.outer, 20);
            EXPECT_TRUE(cfg.layout(2).gaps.smart);
            EXPECT_EQ(cfg.layout(2).border.width, 0);
            EXPECT_NEAR(cfg.layout(2).border.active_color[0], 17.0f / 255.0f, 1e-4f);

            EXPECT_EQ(cfg.layout(3).mode, Layout::Dwindle);
            EXPECT_EQ(cfg.layout(3).gaps.inner, 12);
            EXPECT_FALSE(cfg.layout(3).gaps.smart);
            EXPECT_EQ(cfg.layout(3).border.width, 4);

            const auto bad_path = write_config(R"(
                workspace 0 {
                    mode "monocle"
                }
                workspace 2 {
                    unknown-opt 1
                }
                layout {
                    unknown-layout 1
                }
            )");
            const Config bad_cfg(nullptr, bad_path);
            ASSERT_TRUE(bad_cfg.has_errors());
            ASSERT_EQ(bad_cfg.errors().size(), 3U);
            EXPECT_NE(bad_cfg.errors()[0].message.find(">= 1"), std::string::npos);
            EXPECT_NE(bad_cfg.errors()[1].message.find("workspace 2"), std::string::npos);
            EXPECT_NE(bad_cfg.errors()[2].message.find("unknown-layout"), std::string::npos);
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
            int error_count = 0;
            cfg.set_on_reload([&] { ++reload_count; });
            cfg.set_on_error([&] { ++error_count; });

            EXPECT_FALSE(cfg.has_errors());
            EXPECT_EQ(cfg.layout().mode, Layout::Master);
            EXPECT_EQ(cfg.layout().gaps.inner, 4);

            write_config("layout { unclosed");
            EXPECT_FALSE(cfg.reload());
            EXPECT_EQ(reload_count, 0);
            EXPECT_EQ(error_count, 1);
            ASSERT_TRUE(cfg.has_errors());
            EXPECT_EQ(cfg.errors()[0].loc, (std::optional<kdl::SourceLoc>{kdl::SourceLoc{.line = 1, .column = 8}}));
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
            EXPECT_EQ(error_count, 1);
            EXPECT_FALSE(cfg.has_errors());
            EXPECT_EQ(cfg.layout().mode, Layout::Monocle);
            EXPECT_EQ(cfg.layout().gaps.inner, 16);
        }

        TEST_F(ConfigTest, RecordsSemanticErrorLocationsAndClearsOnCleanReload) {
            const auto path = write_config("unknown-section {}\n"
                                           "layout {\n"
                                           "    gaps { inner -1; }\n"
                                           "}\n"
                                           "binds {\n"
                                           "    Mod+T { spawn; }\n"
                                           "}\n"
                                           "autostart {\n"
                                           "    unknown-action\n"
                                           "}\n");

            Config cfg(nullptr, path);
            ASSERT_TRUE(cfg.has_errors());
            ASSERT_EQ(cfg.errors().size(), 4U);
            EXPECT_EQ(cfg.errors()[0].loc, (std::optional<kdl::SourceLoc>{kdl::SourceLoc{.line = 1, .column = 1}}));
            EXPECT_EQ(cfg.errors()[1].loc, (std::optional<kdl::SourceLoc>{kdl::SourceLoc{.line = 3, .column = 18}}));
            EXPECT_EQ(cfg.errors()[2].loc, (std::optional<kdl::SourceLoc>{kdl::SourceLoc{.line = 6, .column = 13}}));
            EXPECT_EQ(cfg.errors()[3].loc, (std::optional<kdl::SourceLoc>{kdl::SourceLoc{.line = 9, .column = 5}}));

            write_config("layout {\n    gaps { inner 8; }\n}\n");
            EXPECT_TRUE(cfg.reload());
            EXPECT_FALSE(cfg.has_errors());
            EXPECT_TRUE(cfg.errors().empty());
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
            EXPECT_FALSE(cfg.has_errors());
            EXPECT_FALSE(cfg.keybinds().empty());
        }

    }

}
