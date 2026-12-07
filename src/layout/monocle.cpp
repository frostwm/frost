#include "frost/layout.hpp"

#include <algorithm>
#include <cstddef>
#include <vector>

namespace frost::layout {

    namespace {

        [[nodiscard]] wlr_box cell_box(const Context& ctx) noexcept {
            return solitary_box(ctx.usable, ctx.config);
        }

        class Monocle final : public Base {
        public:
            [[nodiscard]] Layout mode() const noexcept override { return Layout::Monocle; }
            [[nodiscard]] bool is_solitary(size_t /*tiled_count*/) const noexcept override { return true; }
            [[nodiscard]] bool hides_unfocused() const noexcept override { return true; }
            [[nodiscard]] bool can_resize(size_t /*tiled_count*/) const noexcept override { return false; }

            [[nodiscard]] std::vector<Placement> arrange(const Context& ctx) override {
                std::vector<Placement> placements;
                placements.reserve(ctx.windows.size());
                const wlr_box box = cell_box(ctx);
                for (Window* w : ctx.windows) {
                    placements.push_back({.window = w, .box = box});
                }
                return placements;
            }

            [[nodiscard]] wlr_box next_tile_box(const Context& ctx) const noexcept override { return cell_box(ctx); }

            [[nodiscard]] Window* window_in_direction(const Context& ctx, const Window* focused, Direction dir,
                                                      bool has_adj_output) const noexcept override {
                const size_t count = ctx.windows.size();
                if (!focused || count <= 1) {
                    return nullptr;
                }
                const auto it = std::ranges::find(ctx.windows, focused);
                if (it == ctx.windows.end()) {
                    return nullptr;
                }

                const auto index = static_cast<size_t>(it - ctx.windows.begin());
                const bool at_edge = (dir == Direction::Left || dir == Direction::Right) ||
                                     (dir == Direction::Up && index == 0) ||
                                     (dir == Direction::Down && index == count - 1);
                const size_t target_idx = (dir == Direction::Down || dir == Direction::Right)
                                              ? ((index + 1) % count)
                                              : ((index + count - 1) % count);
                return (at_edge && has_adj_output) ? nullptr : ctx.windows[target_idx];
            }
        };

    }

    namespace detail {

        std::unique_ptr<Base> create_monocle() {
            return std::make_unique<Monocle>();
        }

    }

}
