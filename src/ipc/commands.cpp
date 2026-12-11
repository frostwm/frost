#include "frost/compositor.hpp"
#include "frost/ipc.hpp"
#include "frost/ipc/protocol.hpp"
#include "frost/layer.hpp"
#include "frost/log.hpp"
#include "frost/output.hpp"
#include "frost/util.hpp"
#include "frost/window.hpp"
#include "frost/workspace.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <unistd.h>
#include <utility>
#include <vector>

namespace frost::ipc {

    using nlohmann::json;

    namespace {

        std::filesystem::path resolve_socket_path(std::string_view wayland_display) {
            const char* runtime_dir = std::getenv("XDG_RUNTIME_DIR");
            if (!runtime_dir || *runtime_dir == '\0') {
                log_error("IPC disabled: XDG_RUNTIME_DIR is not set");
                return {};
            }
            return std::filesystem::path(runtime_dir) / make_socket_name(wayland_display, getpid());
        }

        json output_to_json(const Output* output, const Compositor& compositor) {
            const wlr_output* raw = output->raw();
            const wlr_box box = output->layout_box();
            const bool enabled = output->is_enabled();

            json physical_size = nullptr;
            if (raw->phys_width > 0 && raw->phys_height > 0) {
                physical_size = json::array({raw->phys_width, raw->phys_height});
            }

            json logical = nullptr;
            if (enabled && box.width > 0 && box.height > 0) {
                logical = {
                    {"x", box.x},           {"y", box.y},          {"width", box.width},
                    {"height", box.height}, {"scale", raw->scale}, {"transform", output_transform_name(raw->transform)},
                };
            }

            json modes = json::array();
            std::optional<size_t> current_mode;
            wlr_output_mode* mode = nullptr;
            wl_list_for_each(mode, &raw->modes, link) {
                if (enabled && mode == raw->current_mode) {
                    current_mode = modes.size();
                }
                modes.push_back({
                    {"width", mode->width},
                    {"height", mode->height},
                    {"refresh_mhz", mode->refresh},
                    {"preferred", mode->preferred},
                });
            }

            return {
                {"name", raw->name ? raw->name : ""},
                {"make", raw->make ? raw->make : ""},
                {"model", raw->model ? raw->model : ""},
                {"serial", (raw->serial && *raw->serial != '\0') ? json(raw->serial) : json(nullptr)},
                {"physical_size", std::move(physical_size)},
                {"enabled", enabled},
                {"focused", output == compositor.focused_output()},
                {"vrr_enabled", enabled && raw->adaptive_sync_status == WLR_OUTPUT_ADAPTIVE_SYNC_ENABLED},
                {"logical", std::move(logical)},
                {"modes", std::move(modes)},
                {"current_mode", current_mode ? json(*current_mode) : json(nullptr)},
            };
        }

        json workspace_to_json(const Workspace* ws, const Output* output, const Output* focused_output) {
            const wlr_output* raw = output->raw();
            const bool active = &output->active_workspace() == ws;
            return {
                {"id", ws->id()},
                {"output", raw->name ? raw->name : ""},
                {"active", active},
                {"focused", active && output == focused_output},
                {"urgent", ws->is_urgent()},
                {"window_count", ws->windows().size()},
            };
        }

        json window_to_json(const Window* window, const Window* focused_window) {
            const Workspace* ws = window->workspace();
            const Output* out = window->output();
            const wlr_box box = window->visible_box();
            const std::optional<pid_t> pid = window->pid();

            return {
                {"id", window->id()},
                {"title", window->title()},
                {"app_id", window->app_id()},
                {"pid", pid ? json(*pid) : json(nullptr)},
                {"output", out ? json(out->raw()->name ? out->raw()->name : "") : json(nullptr)},
                {"workspace_id", ws ? json(ws->id()) : json(nullptr)},
                {"focused", window == focused_window},
                {"floating", window->is_floating()},
                {"maximized", window->is_maximized()},
                {"fullscreen", window->is_fullscreen()},
                {"urgent", window->is_urgent()},
                {"xwayland", window->is_xwayland()},
                {"geometry", {{"x", box.x}, {"y", box.y}, {"width", box.width}, {"height", box.height}}},
            };
        }

        [[nodiscard]] constexpr std::string_view layer_name(zwlr_layer_shell_v1_layer layer) noexcept {
            switch (layer) {
                case ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND:
                    return "background";
                case ZWLR_LAYER_SHELL_V1_LAYER_BOTTOM:
                    return "bottom";
                case ZWLR_LAYER_SHELL_V1_LAYER_TOP:
                    return "top";
                case ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY:
                    return "overlay";
            }
            return "top";
        }

        [[nodiscard]] constexpr std::string_view
        keyboard_interactivity_name(zwlr_layer_surface_v1_keyboard_interactivity mode) noexcept {
            switch (mode) {
                case ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE:
                    return "none";
                case ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE:
                    return "exclusive";
                case ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_ON_DEMAND:
                    return "on-demand";
            }
            return "none";
        }

        json layer_to_json(const Layer* layer) {
            const wlr_layer_surface_v1* raw = layer->raw();
            const wlr_output* out_raw = layer->output().raw();
            const wlr_surface* surf = layer->surface();

            int x = 0;
            int y = 0;
            if (const scene::Tree* tree = layer->scene_tree(); tree && !tree->coords(x, y)) {
                x = 0;
                y = 0;
            }
            const int width =
                (surf && surf->current.width > 0) ? surf->current.width : static_cast<int>(raw->current.actual_width);
            const int height = (surf && surf->current.height > 0) ? surf->current.height
                                                                  : static_cast<int>(raw->current.actual_height);

            return {
                {"namespace", raw->_namespace ? raw->_namespace : ""},
                {"output", out_raw->name ? out_raw->name : ""},
                {"layer", layer_name(layer->layer())},
                {"keyboard_interactivity", keyboard_interactivity_name(raw->current.keyboard_interactive)},
                {"exclusive_zone", layer->exclusive_zone()},
                {"geometry", {{"x", x}, {"y", y}, {"width", width}, {"height", height}}},
            };
        }

        std::optional<std::string> handle_outputs(Compositor& compositor, Request&) {
            json list = json::array();
            for (const auto& out : compositor.outputs()) {
                list.push_back(output_to_json(out.get(), compositor));
            }
            return make_ok(list);
        }

        std::optional<std::string> handle_workspaces(Compositor& compositor, Request&) {
            const Output* focused_output = compositor.focused_output();
            json list = json::array();
            std::vector<const Workspace*> sorted;
            for (const auto& out : compositor.outputs()) {
                if (out->is_config_disabled()) {
                    continue;
                }
                sorted.clear();
                sorted.reserve(out->workspaces().size());
                for (const auto& ws : out->workspaces()) {
                    sorted.push_back(ws.get());
                }
                std::ranges::sort(sorted, {}, &Workspace::id);
                for (const Workspace* ws : sorted) {
                    list.push_back(workspace_to_json(ws, out.get(), focused_output));
                }
            }
            return make_ok(list);
        }

        std::optional<std::string> handle_windows(Compositor& compositor, Request&) {
            const Window* focused_window = compositor.focused_window();
            json list = json::array();
            for (const auto& win : compositor.windows()) {
                if (!win->is_mapped()) {
                    continue;
                }
                list.push_back(window_to_json(win.get(), focused_window));
            }
            return make_ok(list);
        }

        std::optional<std::string> handle_layers(Compositor& compositor, Request&) {
            json list = json::array();
            for (const auto& out : compositor.outputs()) {
                if (out->is_config_disabled()) {
                    continue;
                }
                for (const auto& layer : out->layers()) {
                    if (!layer->is_mapped()) {
                        continue;
                    }
                    list.push_back(layer_to_json(layer.get()));
                }
            }
            return make_ok(list);
        }

        std::optional<std::string> handle_pick_window(Compositor& compositor, Request& req) {
            if (compositor.is_picking_window()) {
                return make_error("window pick already in progress");
            }
            if (compositor.is_session_locked()) {
                return make_error("cannot pick window while session is locked");
            }
            const AsyncReply reply = req.make_async_reply();
            if (!compositor.start_window_pick([&compositor, reply](const Window* window) {
                    if (window && window->is_mapped()) {
                        reply(make_ok(window_to_json(window, compositor.focused_window())));
                    } else {
                        reply(make_ok(json(nullptr)));
                    }
                })) {
                return make_error("cannot start window pick");
            }
            req.set_async([&compositor] { compositor.cancel_window_pick(); });
            return std::nullopt;
        }

        std::optional<std::string> handle_version(Compositor&, Request&) {
            return make_ok(json{{"version", FROST_VERSION}});
        }

        using CommandHandler = std::optional<std::string> (*)(Compositor&, Request&);

        struct ServerCommand {
            std::string_view name;
            CommandHandler handler;
        };

        constexpr std::array server_commands = {
            ServerCommand{.name = "outputs", .handler = handle_outputs},
            ServerCommand{.name = "workspaces", .handler = handle_workspaces},
            ServerCommand{.name = "windows", .handler = handle_windows},
            ServerCommand{.name = "layers", .handler = handle_layers},
            ServerCommand{.name = "pick-window", .handler = handle_pick_window},
            ServerCommand{.name = "version", .handler = handle_version},
        };

        std::optional<std::string> dispatch_request(Compositor& compositor, Request& req, std::string_view line) {
            try {
                const json parsed = json::parse(line);
                if (!parsed.is_object()) {
                    return make_error("request must be a JSON object");
                }
                const auto cmd_it = parsed.find(key_cmd);
                if (cmd_it == parsed.end() || !cmd_it->is_string()) {
                    return make_error("missing or invalid 'cmd' field");
                }

                const std::string_view cmd = cmd_it->get_ref<const std::string&>();
                const auto it = std::ranges::find(server_commands, cmd, &ServerCommand::name);
                if (it != server_commands.end()) {
                    return it->handler(compositor, req);
                }

                return make_error(std::format("unknown command '{}'", cmd));
            } catch (const std::exception& e) {
                return make_error(std::format("invalid JSON request: {}", e.what()));
            }
        }

    }

    Server::Server(Compositor& compositor, std::string_view wayland_display)
        : Server(
              wl_display_get_event_loop(compositor.display()), resolve_socket_path(wayland_display),
              [&compositor](Request& req, std::string_view line) { return dispatch_request(compositor, req, line); }) {}

}
