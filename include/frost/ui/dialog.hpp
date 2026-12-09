#pragma once

#include "frost/ui/overlay.hpp"
#include "frost/wlroots.hpp"

#include <optional>
#include <vector>

namespace frost::ui {

    class ExitDialog final : public AnimatedOverlay {
    public:
        explicit ExitDialog(Compositor& compositor);

        bool show();
        bool hide(bool immediate = false);

    protected:
        [[nodiscard]] std::optional<TextBoxStyle> current_style() const noexcept override;
        [[nodiscard]] bool add_output_node(const wlr_box& box, const Buffer& buffer) override;
        void clear_nodes() noexcept override { m_output_nodes.clear(); }
        void apply_visuals() noexcept override;

    private:
        struct OutputNode {
            scene::Rect* backdrop = nullptr;
            scene::Buffer* dialog = nullptr;
            int logical_width = 0;
            int logical_height = 0;
            wlr_box box{};
        };

        std::vector<OutputNode> m_output_nodes;
    };

}
