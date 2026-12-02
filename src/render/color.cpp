#include "frost/render/color.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

namespace frost::render {

    namespace {

        constexpr size_t k_max_cached_luts = 16;

    }

    ColorLutCache::~ColorLutCache() {
        clear();
    }

    GLuint ColorLutCache::get_or_create(wlr_color_transform* transform) {
        if (!transform) {
            return 0;
        }

        ++m_tick;
        for (auto& entry : m_entries) {
            if (entry.transform == transform) {
                entry.last_used = m_tick;
                return entry.tex_3d;
            }
        }

        if (m_entries.size() >= k_max_cached_luts) {
            auto oldest = std::ranges::min_element(
                m_entries, [](const Entry& a, const Entry& b) { return a.last_used < b.last_used; });
            if (oldest != m_entries.end()) {
                if (oldest->tex_3d != 0) {
                    glDeleteTextures(1, &oldest->tex_3d);
                }
                if (oldest->transform) {
                    wlr_color_transform_unref(oldest->transform);
                }
                m_entries.erase(oldest);
            }
        }

        constexpr int dim = k_lut_dim;
        constexpr float inv = 1.0f / static_cast<float>(dim - 1);
        std::vector<float> lut_data(static_cast<size_t>(dim) * dim * dim * 3);

        size_t offset = 0;
        for (int b = 0; b < dim; ++b) {
            const float lb = std::pow(static_cast<float>(b) * inv, 2.2f);
            for (int g = 0; g < dim; ++g) {
                const float lg = std::pow(static_cast<float>(g) * inv, 2.2f);
                for (int r = 0; r < dim; ++r) {
                    const float in[3] = {
                        std::pow(static_cast<float>(r) * inv, 2.2f),
                        lg,
                        lb,
                    };
                    float out[3] = {0.0f, 0.0f, 0.0f};
                    wlr_color_transform_eval(transform, out, in);
                    lut_data[offset++] = out[0];
                    lut_data[offset++] = out[1];
                    lut_data[offset++] = out[2];
                }
            }
        }

        GLuint tex = 0;
        glGenTextures(1, &tex);
        glBindTexture(GL_TEXTURE_3D, tex);
        glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        while (glGetError() != GL_NO_ERROR) {
        }
        glTexImage3D(GL_TEXTURE_3D, 0, GL_RGB16F, dim, dim, dim, 0, GL_RGB, GL_FLOAT, lut_data.data());
        const GLenum upload_err = glGetError();
        glBindTexture(GL_TEXTURE_3D, 0);
        if (upload_err != GL_NO_ERROR) {
            glDeleteTextures(1, &tex);
            return 0;
        }

        m_entries.push_back({
            .transform = wlr_color_transform_ref(transform),
            .tex_3d = tex,
            .last_used = m_tick,
        });
        return tex;
    }

    void ColorLutCache::clear() noexcept {
        const bool has_ctx = eglGetCurrentContext() != EGL_NO_CONTEXT;
        for (auto& entry : m_entries) {
            if (has_ctx && entry.tex_3d != 0) {
                glDeleteTextures(1, &entry.tex_3d);
            }
            if (entry.transform) {
                wlr_color_transform_unref(entry.transform);
            }
        }
        m_entries.clear();
    }

}
