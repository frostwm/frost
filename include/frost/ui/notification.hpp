#pragma once

#include "frost/ui/overlay.hpp"
#include "frost/wlroots.hpp"

#include <optional>
#include <span>
#include <string>
#include <vector>

namespace frost {
    struct ConfigError;
}

namespace frost::ui {

    [[nodiscard]] std::string format_config_error_markup(std::span<const ConfigError> errors);

    class ConfigNotification final : public AnimatedOverlay {
    public:
        explicit ConfigNotification(Compositor& compositor);
        ~ConfigNotification() override;

        ConfigNotification(const ConfigNotification&) = delete;
        ConfigNotification& operator=(const ConfigNotification&) = delete;

        void show(std::span<const ConfigError> errors);
        void hide(bool immediate = false);
        bool sync() override;

    protected:
        [[nodiscard]] std::optional<TextBoxStyle> current_style() const noexcept override;
        [[nodiscard]] bool add_output_node(const wlr_box& box, const Buffer& buffer) override;
        void clear_nodes() noexcept override { m_output_nodes.clear(); }
        void apply_visuals() noexcept override;
        void on_shown() noexcept override { arm_timer(); }
        void on_hidden() noexcept override;

    private:
        struct OutputNode {
            scene::Buffer* banner = nullptr;
            int x = 0;
            int height = 0;
            int margin = 0;
        };

        void arm_timer() noexcept;
        void cancel_timer() noexcept;

        wl_event_source* m_hide_timer = nullptr;
        bool m_pending = false;
        std::string m_markup;
        std::vector<OutputNode> m_output_nodes;
    };

}
