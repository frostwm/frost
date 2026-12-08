#pragma once

#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace frost::kdl {

    struct SourceLoc {
        uint32_t line = 1;
        uint32_t column = 1;

        bool operator==(const SourceLoc&) const = default;
    };

    struct Value {
        using Storage = std::variant<std::monostate, bool, int64_t, double, std::string>;

        Storage data;
        std::optional<std::string> type_annotation;
        SourceLoc loc{};

        [[nodiscard]] bool is_null() const noexcept { return std::holds_alternative<std::monostate>(data); }
        [[nodiscard]] bool is_bool() const noexcept { return std::holds_alternative<bool>(data); }
        [[nodiscard]] bool is_int() const noexcept { return std::holds_alternative<int64_t>(data); }
        [[nodiscard]] bool is_float() const noexcept { return std::holds_alternative<double>(data); }
        [[nodiscard]] bool is_number() const noexcept { return is_int() || is_float(); }
        [[nodiscard]] bool is_string() const noexcept { return std::holds_alternative<std::string>(data); }

        [[nodiscard]] std::optional<bool> as_bool() const noexcept {
            if (const auto* val = std::get_if<bool>(&data)) {
                return *val;
            }
            return std::nullopt;
        }

        [[nodiscard]] std::optional<int64_t> as_int() const noexcept {
            if (const auto* val = std::get_if<int64_t>(&data)) {
                return *val;
            }
            return std::nullopt;
        }

        [[nodiscard]] std::optional<double> as_double() const noexcept {
            if (const auto* val = std::get_if<double>(&data)) {
                return *val;
            }
            if (const auto* val = std::get_if<int64_t>(&data)) {
                return static_cast<double>(*val);
            }
            return std::nullopt;
        }

        [[nodiscard]] std::optional<std::string_view> as_string() const noexcept {
            if (const auto* val = std::get_if<std::string>(&data)) {
                return std::string_view(*val);
            }
            return std::nullopt;
        }
    };

    struct Property {
        std::string key;
        Value value;
        SourceLoc loc{};
    };

    struct Node {
        std::string name;
        std::optional<std::string> type_annotation;
        std::vector<Value> args;
        std::vector<Property> properties;
        std::vector<Node> children;
        SourceLoc loc{};
    };

    struct Document {
        std::vector<Node> nodes;
    };

    struct ParseError {
        SourceLoc loc{};
        std::string message;
    };

    [[nodiscard]] std::expected<Document, ParseError> parse(std::string_view input);

}
