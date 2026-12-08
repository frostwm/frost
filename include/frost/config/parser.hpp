#pragma once

#include "frost/config.hpp"

#include <algorithm>
#include <cstdint>
#include <expected>
#include <string_view>
#include <vector>

namespace frost::config {

    struct ParseResult {
        ConfigData data;
        std::vector<ConfigError> errors;
    };

    [[nodiscard]] constexpr bool iequals(std::string_view a, std::string_view b) noexcept {
        return std::ranges::equal(a, b, [](char x, char y) noexcept {
            const auto lower = [](char c) noexcept {
                return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
            };
            return lower(x) == lower(y);
        });
    }

    [[nodiscard]] std::expected<ParseResult, ConfigError> parse(std::string_view content, uint32_t mod_key);

}
