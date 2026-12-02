#pragma once

#include "frost/render/egl.hpp"
#include "frost/wlroots.hpp"

#include <cstdint>

namespace frost::render {

    class Renderer;
    struct RenderTarget;

    struct Pass {
        wlr_render_pass base{};
        Renderer* renderer = nullptr;
        wlr_buffer* buffer = nullptr;
        RenderTarget* target = nullptr;
        wlr_color_transform* color_transform = nullptr;
        wlr_drm_syncobj_timeline* signal_timeline = nullptr;
        uint64_t signal_point = 0;
        int width = 0;
        int height = 0;
        pixman_region32_t dirty{};
        EglContextState ctx_state{};
        bool use_linear = false;
        bool failed = false;

        static Pass* from_wlr(wlr_render_pass* wlr_pass) noexcept;
        static Pass* begin(Renderer& renderer, wlr_buffer* buffer, const wlr_buffer_pass_options* options);

        void add_rect(const wlr_render_rect_options& options);
        void add_texture(const wlr_render_texture_options& options);
        bool submit();
    };

}
