#include "frost/config/kdl.hpp"

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <format>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace frost::kdl {

    namespace {

        constexpr uint32_t max_nesting_depth = 128;

        [[nodiscard]] bool is_unicode_space(char32_t cp) noexcept {
            return cp == 0x0009 || cp == 0x0020 || cp == 0x00A0 || cp == 0x1680 || (cp >= 0x2000 && cp <= 0x200A) ||
                   cp == 0x202F || cp == 0x205F || cp == 0x3000;
        }

        [[nodiscard]] bool is_newline(char32_t cp) noexcept {
            return cp == 0x000A || cp == 0x000B || cp == 0x000C || cp == 0x000D || cp == 0x0085 || cp == 0x2028 ||
                   cp == 0x2029;
        }

        [[nodiscard]] bool is_disallowed(char32_t cp) noexcept {
            return (cp <= 0x0008) || (cp >= 0x000E && cp <= 0x001F) || cp == 0x007F || cp == 0xFEFF ||
                   (cp >= 0xD800 && cp <= 0xDFFF) || cp == 0x200E || cp == 0x200F || (cp >= 0x202A && cp <= 0x202E) ||
                   (cp >= 0x2066 && cp <= 0x2069);
        }

        [[nodiscard]] bool is_syntax_char(char32_t cp) noexcept {
            switch (cp) {
                case '/':
                case '\\':
                case '(':
                case ')':
                case '{':
                case '}':
                case ';':
                case '[':
                case ']':
                case '"':
                case '#':
                case '=':
                    return true;
                default:
                    return false;
            }
        }

        [[nodiscard]] bool is_identifier_char(char32_t cp) noexcept {
            return !is_disallowed(cp) && !is_unicode_space(cp) && !is_newline(cp) && !is_syntax_char(cp);
        }

        [[nodiscard]] bool is_ascii_digit(char32_t cp) noexcept {
            return cp >= '0' && cp <= '9';
        }

        [[nodiscard]] bool is_hex_digit(char32_t cp) noexcept {
            return (cp >= '0' && cp <= '9') || (cp >= 'a' && cp <= 'f') || (cp >= 'A' && cp <= 'F');
        }

        [[nodiscard]] bool is_octal_digit(char32_t cp) noexcept {
            return cp >= '0' && cp <= '7';
        }

        [[nodiscard]] bool is_binary_digit(char32_t cp) noexcept {
            return cp == '0' || cp == '1';
        }

        [[nodiscard]] bool is_v1_keyword(std::string_view s) noexcept {
            return s == "true" || s == "false" || s == "null" || s == "inf" || s == "-inf" || s == "nan";
        }

        [[nodiscard]] bool looks_like_number(std::string_view s) noexcept {
            if (s.empty()) {
                return false;
            }
            size_t i = 0;
            if (s[0] == '+' || s[0] == '-') {
                i = 1;
                if (i >= s.size()) {
                    return false;
                }
            }
            if (s[i] == '.') {
                return i + 1 < s.size() && is_ascii_digit(static_cast<unsigned char>(s[i + 1]));
            }
            return is_ascii_digit(static_cast<unsigned char>(s[i]));
        }

        void append_utf8(std::string& out, char32_t cp) {
            if (cp < 0x80) {
                out.push_back(static_cast<char>(cp));
            } else if (cp < 0x800) {
                out.push_back(static_cast<char>(0xC0U | (cp >> 6U)));
                out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
            } else if (cp < 0x10000) {
                out.push_back(static_cast<char>(0xE0U | (cp >> 12U)));
                out.push_back(static_cast<char>(0x80U | ((cp >> 6U) & 0x3FU)));
                out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
            } else {
                out.push_back(static_cast<char>(0xF0U | (cp >> 18U)));
                out.push_back(static_cast<char>(0x80U | ((cp >> 12U) & 0x3FU)));
                out.push_back(static_cast<char>(0x80U | ((cp >> 6U) & 0x3FU)));
                out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
            }
        }

        struct DecodedChar {
            char32_t cp = 0;
            size_t len = 0;
        };

        [[nodiscard]] std::optional<DecodedChar> decode_utf8(std::string_view input, size_t pos) noexcept {
            if (pos >= input.size()) {
                return std::nullopt;
            }
            const auto b0 = static_cast<unsigned char>(input[pos]);
            if (b0 < 0x80U) {
                return DecodedChar{.cp = b0, .len = 1};
            }
            auto cont = [input](size_t idx) noexcept -> std::optional<uint32_t> {
                if (idx >= input.size()) {
                    return std::nullopt;
                }
                const auto b = static_cast<unsigned char>(input[idx]);
                if ((b & 0xC0U) != 0x80U) {
                    return std::nullopt;
                }
                return static_cast<uint32_t>(b & 0x3FU);
            };
            if (b0 >= 0xC2U && b0 <= 0xDFU) {
                if (auto c1 = cont(pos + 1)) {
                    return DecodedChar{.cp = ((static_cast<char32_t>(b0 & 0x1FU) << 6U) | *c1), .len = 2};
                }
                return std::nullopt;
            }
            if (b0 >= 0xE0U && b0 <= 0xEFU) {
                const auto c1 = cont(pos + 1);
                const auto c2 = cont(pos + 2);
                if (!c1 || !c2) {
                    return std::nullopt;
                }
                const auto b1 = static_cast<unsigned char>(input[pos + 1]);
                if ((b0 == 0xE0U && b1 < 0xA0U) || (b0 == 0xEDU && b1 >= 0xA0U)) {
                    return std::nullopt;
                }
                const char32_t cp = (static_cast<char32_t>(b0 & 0x0FU) << 12U) | (*c1 << 6U) | *c2;
                return DecodedChar{.cp = cp, .len = 3};
            }
            if (b0 >= 0xF0U && b0 <= 0xF4U) {
                const auto c1 = cont(pos + 1);
                const auto c2 = cont(pos + 2);
                const auto c3 = cont(pos + 3);
                if (!c1 || !c2 || !c3) {
                    return std::nullopt;
                }
                const auto b1 = static_cast<unsigned char>(input[pos + 1]);
                if ((b0 == 0xF0U && b1 < 0x90U) || (b0 == 0xF4U && b1 >= 0x90U)) {
                    return std::nullopt;
                }
                const char32_t cp = (static_cast<char32_t>(b0 & 0x07U) << 18U) | (*c1 << 12U) | (*c2 << 6U) | *c3;
                return DecodedChar{.cp = cp, .len = 4};
            }
            return std::nullopt;
        }

        class Parser {
        public:
            explicit Parser(std::string_view input) noexcept : m_input(input) {}

            [[nodiscard]] std::expected<Document, ParseError> parse_document() {
                if (auto err = validate_utf8_and_bom()) {
                    return std::unexpected(std::move(*err));
                }

                Document doc;
                if (auto err = parse_nodes(doc.nodes, /*in_children=*/false, 0)) {
                    return std::unexpected(std::move(*err));
                }
                return doc;
            }

        private:
            struct Cursor {
                size_t pos = 0;
                SourceLoc loc{};
            };

            struct MultilineSegment {
                std::string text;
                bool escaped = false;
            };

            [[nodiscard]] Cursor save() const noexcept { return Cursor{.pos = m_pos, .loc = m_loc}; }

            void restore(Cursor c) noexcept {
                m_pos = c.pos;
                m_loc = c.loc;
            }

            [[nodiscard]] bool eof() const noexcept { return m_pos >= m_input.size(); }

            [[nodiscard]] char32_t peek_cp(size_t byte_offset = 0) const noexcept {
                if (m_pos + byte_offset >= m_input.size()) {
                    return 0;
                }
                const auto decoded = decode_utf8(m_input, m_pos + byte_offset);
                return decoded ? decoded->cp : 0;
            }

            [[nodiscard]] bool starts_with(std::string_view prefix) const noexcept {
                return m_input.substr(m_pos).starts_with(prefix);
            }

            static void step_loc(SourceLoc& loc, char32_t cp, std::string_view input, size_t& pos) noexcept {
                if (cp == '\r' && pos < input.size() && input[pos] == '\n') {
                    ++pos;
                    ++loc.line;
                    loc.column = 1;
                } else if (is_newline(cp)) {
                    ++loc.line;
                    loc.column = 1;
                } else {
                    ++loc.column;
                }
            }

            char32_t advance() noexcept {
                const auto decoded = decode_utf8(m_input, m_pos);
                if (!decoded) {
                    m_pos = m_input.size();
                    return 0;
                }
                const char32_t cp = decoded->cp;
                m_pos += decoded->len;
                step_loc(m_loc, cp, m_input, m_pos);
                return cp;
            }

            bool consume_newline() noexcept {
                if (eof() || !is_newline(peek_cp())) {
                    return false;
                }
                advance();
                return true;
            }

            [[nodiscard]] std::optional<ParseError> validate_utf8_and_bom() {
                size_t pos = 0;
                SourceLoc loc{};
                if (m_input.starts_with("\xEF\xBB\xBF")) {
                    pos = 3;
                    m_pos = 3;
                }
                while (pos < m_input.size()) {
                    const auto decoded = decode_utf8(m_input, pos);
                    if (!decoded) {
                        return ParseError{.loc = loc, .message = "invalid UTF-8 sequence"};
                    }
                    if (is_disallowed(decoded->cp)) {
                        return ParseError{
                            .loc = loc,
                            .message = std::format("disallowed character U+{:04X}", static_cast<uint32_t>(decoded->cp)),
                        };
                    }
                    pos += decoded->len;
                    step_loc(loc, decoded->cp, m_input, pos);
                }
                return std::nullopt;
            }

            [[nodiscard]] std::optional<ParseError> skip_block_comment() {
                const SourceLoc start = m_loc;
                advance();
                advance();
                uint32_t depth = 1;
                while (!eof() && depth > 0) {
                    if (starts_with("/*")) {
                        advance();
                        advance();
                        ++depth;
                    } else if (starts_with("*/")) {
                        advance();
                        advance();
                        --depth;
                    } else {
                        advance();
                    }
                }
                if (depth > 0) {
                    return ParseError{.loc = start, .message = "unterminated block comment"};
                }
                return std::nullopt;
            }

            void skip_line_comment() noexcept {
                advance();
                advance();
                while (!eof() && !is_newline(peek_cp())) {
                    advance();
                }
            }

            [[nodiscard]] std::expected<bool, ParseError> skip_ws() {
                bool consumed = false;
                while (!eof()) {
                    if (is_unicode_space(peek_cp())) {
                        advance();
                        consumed = true;
                    } else if (starts_with("/*")) {
                        if (auto err = skip_block_comment()) {
                            return std::unexpected(std::move(*err));
                        }
                        consumed = true;
                    } else {
                        break;
                    }
                }
                return consumed;
            }

            [[nodiscard]] std::optional<ParseError> skip_escline() {
                advance();
                if (auto ws = skip_ws(); !ws) {
                    return std::move(ws.error());
                }
                if (starts_with("//")) {
                    skip_line_comment();
                }
                if (eof() || consume_newline()) {
                    return std::nullopt;
                }
                return ParseError{.loc = m_loc, .message = "expected newline after line continuation"};
            }

            [[nodiscard]] std::expected<bool, ParseError> skip_node_space() {
                bool consumed = false;
                while (!eof()) {
                    auto ws = skip_ws();
                    if (!ws) {
                        return std::unexpected(std::move(ws.error()));
                    }
                    if (*ws) {
                        consumed = true;
                    }
                    if (peek_cp() == '\\') {
                        if (auto err = skip_escline()) {
                            return std::unexpected(std::move(*err));
                        }
                        consumed = true;
                    } else {
                        break;
                    }
                }
                return consumed;
            }

            [[nodiscard]] std::optional<ParseError> skip_linespace() {
                while (!eof()) {
                    auto ns = skip_node_space();
                    if (!ns) {
                        return std::move(ns.error());
                    }
                    if (consume_newline()) {
                        continue;
                    }
                    if (starts_with("//")) {
                        skip_line_comment();
                        continue;
                    }
                    break;
                }
                return std::nullopt;
            }

            [[nodiscard]] std::expected<std::optional<std::string>, ParseError> parse_type_annotation() {
                if (peek_cp() != '(') {
                    return std::nullopt;
                }
                const SourceLoc open_loc = m_loc;
                advance();
                if (auto ns = skip_node_space(); !ns) {
                    return std::unexpected(std::move(ns.error()));
                }
                auto name = parse_string();
                if (!name) {
                    return std::unexpected(std::move(name.error()));
                }
                if (auto ns = skip_node_space(); !ns) {
                    return std::unexpected(std::move(ns.error()));
                }
                if (eof() || peek_cp() != ')') {
                    return std::unexpected(ParseError{
                        .loc = eof() ? open_loc : m_loc,
                        .message = "expected ')' to close type annotation",
                    });
                }
                advance();
                if (auto ns = skip_node_space(); !ns) {
                    return std::unexpected(std::move(ns.error()));
                }
                return std::optional<std::string>(std::move(*name));
            }

            [[nodiscard]] std::optional<std::expected<std::string, ParseError>> try_parse_raw_string() {
                if (peek_cp() != '#') {
                    return std::nullopt;
                }
                const Cursor saved = save();
                size_t hashes = 0;
                while (!eof() && peek_cp() == '#') {
                    advance();
                    ++hashes;
                }
                if (starts_with(R"(""")")) {
                    return parse_multiline_raw_string(hashes, saved.loc);
                }
                if (peek_cp() == '"') {
                    return parse_raw_string(hashes, saved.loc);
                }
                restore(saved);
                return std::nullopt;
            }

            [[nodiscard]] std::expected<std::string, ParseError> parse_string() {
                if (eof()) {
                    return std::unexpected(ParseError{.loc = m_loc, .message = "expected string or identifier"});
                }
                if (starts_with(R"(""")")) {
                    return parse_multiline_quoted_string();
                }
                if (peek_cp() == '"') {
                    return parse_quoted_string();
                }
                if (peek_cp() == '#') {
                    if (auto raw = try_parse_raw_string()) {
                        return std::move(*raw);
                    }
                    return std::unexpected(ParseError{.loc = m_loc, .message = "expected string or identifier"});
                }
                return parse_identifier();
            }

            [[nodiscard]] std::expected<std::string, ParseError> parse_identifier() {
                const SourceLoc start = m_loc;
                const size_t start_pos = m_pos;
                while (!eof() && is_identifier_char(peek_cp())) {
                    advance();
                }
                const std::string_view text = m_input.substr(start_pos, m_pos - start_pos);
                if (text.empty()) {
                    std::string msg;
                    if (eof()) {
                        msg = "unexpected end of input";
                    } else if (is_newline(peek_cp())) {
                        msg = "unexpected newline";
                    } else if (const auto decoded = decode_utf8(m_input, m_pos)) {
                        msg = std::format("unexpected '{}'", m_input.substr(m_pos, decoded->len));
                    } else {
                        msg = "unexpected character";
                    }
                    return std::unexpected(ParseError{.loc = start, .message = std::move(msg)});
                }
                if (is_v1_keyword(text)) {
                    return std::unexpected(ParseError{
                        .loc = start,
                        .message = std::format("bare '{}' is not valid in KDL v2; use '#{}'", text, text),
                    });
                }
                if (looks_like_number(text)) {
                    return std::unexpected(ParseError{
                        .loc = start,
                        .message = std::format("invalid identifier '{}' (quote strings starting with a number)", text),
                    });
                }
                return std::string(text);
            }

            [[nodiscard]] std::optional<ParseError> parse_escape(std::string& out) {
                const SourceLoc esc_loc = m_loc;
                advance();
                if (eof()) {
                    return ParseError{.loc = esc_loc, .message = "unterminated escape sequence"};
                }
                const char32_t cp = peek_cp();
                if (is_unicode_space(cp) || is_newline(cp)) {
                    while (!eof() && (is_unicode_space(peek_cp()) || is_newline(peek_cp()))) {
                        advance();
                    }
                    return std::nullopt;
                }
                advance();
                switch (cp) {
                    case 'n':
                        out.push_back('\n');
                        return std::nullopt;
                    case 'r':
                        out.push_back('\r');
                        return std::nullopt;
                    case 't':
                        out.push_back('\t');
                        return std::nullopt;
                    case '\\':
                        out.push_back('\\');
                        return std::nullopt;
                    case '"':
                        out.push_back('"');
                        return std::nullopt;
                    case 'b':
                        out.push_back('\b');
                        return std::nullopt;
                    case 'f':
                        out.push_back('\f');
                        return std::nullopt;
                    case 's':
                        out.push_back(' ');
                        return std::nullopt;
                    case 'u': {
                        if (eof() || peek_cp() != '{') {
                            return ParseError{.loc = esc_loc, .message = "expected '{' after '\\u'"};
                        }
                        advance();
                        const size_t hex_start = m_pos;
                        while (!eof() && is_hex_digit(peek_cp())) {
                            advance();
                        }
                        const std::string_view hex = m_input.substr(hex_start, m_pos - hex_start);
                        if (eof() || peek_cp() != '}' || hex.empty() || hex.size() > 6) {
                            return ParseError{.loc = esc_loc, .message = "invalid unicode escape sequence"};
                        }
                        advance();
                        uint32_t val = 0;
                        const auto [ptr, ec] = std::from_chars(hex.data(), hex.data() + hex.size(), val, 16);
                        if (ec != std::errc{} || ptr != hex.data() + hex.size() || val > 0x10FFFFU ||
                            (val >= 0xD800U && val <= 0xDFFFU)) {
                            return ParseError{.loc = esc_loc, .message = "unicode escape out of valid scalar range"};
                        }
                        append_utf8(out, static_cast<char32_t>(val));
                        return std::nullopt;
                    }
                    default:
                        return ParseError{.loc = esc_loc, .message = "invalid escape sequence"};
                }
            }

            [[nodiscard]] std::expected<std::string, ParseError> parse_quoted_string() {
                const SourceLoc start = m_loc;
                advance();
                std::string out;
                while (!eof()) {
                    const char32_t cp = peek_cp();
                    if (cp == '"') {
                        advance();
                        return out;
                    }
                    if (is_newline(cp)) {
                        return std::unexpected(ParseError{.loc = m_loc, .message = "unescaped newline in string"});
                    }
                    if (cp == '\\') {
                        if (auto err = parse_escape(out)) {
                            return std::unexpected(std::move(*err));
                        }
                    } else {
                        append_utf8(out, advance());
                    }
                }
                return std::unexpected(ParseError{.loc = start, .message = "unterminated string literal"});
            }

            [[nodiscard]] static std::expected<std::string, ParseError>
            dedent_multiline(const std::vector<std::vector<MultilineSegment>>& lines, std::string_view prefix,
                             SourceLoc start_loc) {
                std::string out;
                for (size_t i = 0; i < lines.size(); ++i) {
                    if (i > 0) {
                        out.push_back('\n');
                    }
                    const auto& segs = lines[i];
                    bool all_unescaped_ws = true;
                    for (const auto& seg : segs) {
                        if (seg.escaped) {
                            all_unescaped_ws = false;
                            break;
                        }
                        size_t p = 0;
                        while (p < seg.text.size()) {
                            const auto d = decode_utf8(seg.text, p);
                            if (!d || !is_unicode_space(d->cp)) {
                                all_unescaped_ws = false;
                                break;
                            }
                            p += d->len;
                        }
                        if (!all_unescaped_ws) {
                            break;
                        }
                    }
                    if (all_unescaped_ws) {
                        continue;
                    }

                    size_t need = prefix.size();
                    for (const auto& seg : segs) {
                        if (need == 0) {
                            out.append(seg.text);
                            continue;
                        }
                        if (seg.escaped) {
                            return std::unexpected(ParseError{
                                .loc = start_loc,
                                .message = "multiline string line does not match closing indentation",
                            });
                        }
                        const size_t take = std::min(need, seg.text.size());
                        const std::string_view expected = prefix.substr(prefix.size() - need, take);
                        if (seg.text.substr(0, take) != expected) {
                            return std::unexpected(ParseError{
                                .loc = start_loc,
                                .message = "multiline string line does not match closing indentation",
                            });
                        }
                        need -= take;
                        if (take < seg.text.size()) {
                            out.append(seg.text.substr(take));
                        }
                    }
                    if (need > 0) {
                        return std::unexpected(ParseError{
                            .loc = start_loc,
                            .message = "multiline string line does not match closing indentation",
                        });
                    }
                }
                return out;
            }

            [[nodiscard]] static std::expected<std::string, ParseError>
            extract_closing_indent(const std::vector<MultilineSegment>& closing_line, SourceLoc loc,
                                   std::string_view err_msg) {
                std::string prefix;
                for (const auto& seg : closing_line) {
                    if (seg.escaped) {
                        return std::unexpected(ParseError{.loc = loc, .message = std::string(err_msg)});
                    }
                    size_t p = 0;
                    while (p < seg.text.size()) {
                        const auto d = decode_utf8(seg.text, p);
                        if (!d || !is_unicode_space(d->cp)) {
                            return std::unexpected(ParseError{.loc = loc, .message = std::string(err_msg)});
                        }
                        p += d->len;
                    }
                    prefix.append(seg.text);
                }
                return prefix;
            }

            [[nodiscard]] std::expected<std::string, ParseError> parse_multiline_quoted_string() {
                const SourceLoc start = m_loc;
                advance();
                advance();
                advance();
                if (!consume_newline()) {
                    return std::unexpected(
                        ParseError{.loc = m_loc, .message = "multiline string must start with a newline"});
                }

                std::vector<std::vector<MultilineSegment>> lines(1);
                auto push_raw = [&lines](char32_t cp) {
                    auto& cur = lines.back();
                    if (cur.empty() || cur.back().escaped) {
                        cur.push_back(MultilineSegment{.text = {}, .escaped = false});
                    }
                    append_utf8(cur.back().text, cp);
                };

                while (!eof()) {
                    if (starts_with(R"(""")")) {
                        auto prefix = extract_closing_indent(lines.back(), m_loc,
                                                             R"(closing '"""' must be preceded only by whitespace)");
                        if (!prefix) {
                            return std::unexpected(std::move(prefix.error()));
                        }
                        advance();
                        advance();
                        advance();
                        lines.pop_back();
                        return dedent_multiline(lines, *prefix, start);
                    }
                    if (peek_cp() == '\\') {
                        std::string escaped_text;
                        if (auto err = parse_escape(escaped_text)) {
                            return std::unexpected(std::move(*err));
                        }
                        if (!escaped_text.empty()) {
                            lines.back().push_back(MultilineSegment{.text = std::move(escaped_text), .escaped = true});
                        }
                        continue;
                    }
                    if (consume_newline()) {
                        lines.emplace_back();
                        continue;
                    }
                    push_raw(advance());
                }
                return std::unexpected(ParseError{.loc = start, .message = "unterminated multiline string"});
            }

            [[nodiscard]] bool matches_raw_close(size_t quotes, size_t hashes) const noexcept {
                if (m_pos + quotes + hashes > m_input.size()) {
                    return false;
                }
                for (size_t i = 0; i < quotes; ++i) {
                    if (m_input[m_pos + i] != '"') {
                        return false;
                    }
                }
                for (size_t i = 0; i < hashes; ++i) {
                    if (m_input[m_pos + quotes + i] != '#') {
                        return false;
                    }
                }
                return true;
            }

            [[nodiscard]] std::expected<std::string, ParseError> parse_raw_string(size_t hashes, SourceLoc start) {
                advance();
                const size_t body_start = m_pos;
                while (!eof()) {
                    if (matches_raw_close(1, hashes)) {
                        std::string out(m_input.substr(body_start, m_pos - body_start));
                        for (size_t i = 0; i < 1 + hashes; ++i) {
                            advance();
                        }
                        return out;
                    }
                    if (is_newline(peek_cp())) {
                        return std::unexpected(
                            ParseError{.loc = m_loc, .message = "newline in single-line raw string"});
                    }
                    advance();
                }
                return std::unexpected(ParseError{.loc = start, .message = "unterminated raw string literal"});
            }

            [[nodiscard]] std::expected<std::string, ParseError> parse_multiline_raw_string(size_t hashes,
                                                                                            SourceLoc start) {
                advance();
                advance();
                advance();
                if (!consume_newline()) {
                    return std::unexpected(
                        ParseError{.loc = m_loc, .message = "multiline raw string must start with a newline"});
                }

                std::vector<std::vector<MultilineSegment>> lines(1);
                while (!eof()) {
                    if (matches_raw_close(3, hashes)) {
                        auto prefix = extract_closing_indent(
                            lines.back(), m_loc, "closing raw multiline delimiter must be preceded only by whitespace");
                        if (!prefix) {
                            return std::unexpected(std::move(prefix.error()));
                        }
                        for (size_t i = 0; i < 3 + hashes; ++i) {
                            advance();
                        }
                        lines.pop_back();
                        return dedent_multiline(lines, *prefix, start);
                    }
                    if (consume_newline()) {
                        lines.emplace_back();
                        continue;
                    }
                    auto& cur = lines.back();
                    if (cur.empty()) {
                        cur.push_back(MultilineSegment{.text = {}, .escaped = false});
                    }
                    append_utf8(cur.back().text, advance());
                }
                return std::unexpected(ParseError{.loc = start, .message = "unterminated multiline raw string"});
            }

            [[nodiscard]] std::expected<Value, ParseError> parse_keyword_or_raw_string() {
                const SourceLoc start = m_loc;
                if (auto raw = try_parse_raw_string()) {
                    if (!*raw) {
                        return std::unexpected(std::move(raw->error()));
                    }
                    return Value{.data = std::move(**raw), .type_annotation = std::nullopt, .loc = start};
                }
                advance();
                const size_t kw_start = m_pos;
                while (!eof() && is_identifier_char(peek_cp())) {
                    advance();
                }
                const std::string_view kw = m_input.substr(kw_start, m_pos - kw_start);
                if (kw == "true") {
                    return Value{.data = true, .type_annotation = std::nullopt, .loc = start};
                }
                if (kw == "false") {
                    return Value{.data = false, .type_annotation = std::nullopt, .loc = start};
                }
                if (kw == "null") {
                    return Value{.data = std::monostate{}, .type_annotation = std::nullopt, .loc = start};
                }
                if (kw == "inf") {
                    return Value{
                        .data = std::numeric_limits<double>::infinity(),
                        .type_annotation = std::nullopt,
                        .loc = start,
                    };
                }
                if (kw == "-inf") {
                    return Value{
                        .data = -std::numeric_limits<double>::infinity(),
                        .type_annotation = std::nullopt,
                        .loc = start,
                    };
                }
                if (kw == "nan") {
                    return Value{
                        .data = std::numeric_limits<double>::quiet_NaN(),
                        .type_annotation = std::nullopt,
                        .loc = start,
                    };
                }
                return std::unexpected(ParseError{.loc = start, .message = std::format("unknown keyword '#{}'", kw)});
            }

            [[nodiscard]] static std::expected<double, ParseError>
            parse_double_saturated(std::string_view cleaned, std::string_view raw, SourceLoc start, bool negative) {
                double val = 0.0;
                const auto [ptr, ec] = std::from_chars(cleaned.data(), cleaned.data() + cleaned.size(), val);
                if (ec == std::errc{} && ptr == cleaned.data() + cleaned.size()) {
                    return val;
                }
                if (ec != std::errc::result_out_of_range || ptr != cleaned.data() + cleaned.size()) {
                    return std::unexpected(
                        ParseError{.loc = start, .message = std::format("invalid number '{}'", raw)});
                }

                const size_t start_idx = (!cleaned.empty() && cleaned[0] == '-') ? 1 : 0;
                const size_t exp_pos = cleaned.find('e', start_idx);
                const size_t sig_len = (exp_pos == std::string_view::npos ? cleaned.size() : exp_pos) - start_idx;
                const std::string_view sig = cleaned.substr(start_idx, sig_len);
                const size_t dot_pos = sig.find('.');
                const size_t int_end = (dot_pos == std::string_view::npos) ? sig.size() : dot_pos;

                int64_t first_nonzero_exp = 0;
                bool has_nonzero = false;
                for (size_t k = 0; k < sig.size(); ++k) {
                    if (sig[k] == '.' || sig[k] == '0') {
                        continue;
                    }
                    has_nonzero = true;
                    first_nonzero_exp =
                        (k < int_end) ? static_cast<int64_t>(int_end - k - 1) : -static_cast<int64_t>(k - int_end);
                    break;
                }
                if (!has_nonzero) {
                    return negative ? -0.0 : 0.0;
                }

                int64_t exp_val = 0;
                if (exp_pos != std::string_view::npos) {
                    const std::string_view exp_str = cleaned.substr(exp_pos + 1);
                    const bool exp_neg = (!exp_str.empty() && exp_str[0] == '-');
                    const std::string_view exp_digits =
                        (!exp_str.empty() && (exp_str[0] == '+' || exp_str[0] == '-')) ? exp_str.substr(1) : exp_str;
                    constexpr int64_t exp_clamp = std::numeric_limits<int64_t>::max() / 2;
                    int64_t parsed_exp = 0;
                    const auto [eptr, eec] =
                        std::from_chars(exp_digits.data(), exp_digits.data() + exp_digits.size(), parsed_exp, 10);
                    if (eec == std::errc::result_out_of_range) {
                        exp_val = exp_neg ? -exp_clamp : exp_clamp;
                    } else if (eec == std::errc{} && eptr == exp_digits.data() + exp_digits.size()) {
                        parsed_exp = std::min<int64_t>(parsed_exp, exp_clamp);
                        exp_val = exp_neg ? -parsed_exp : parsed_exp;
                    }
                }

                if (first_nonzero_exp > -exp_val) {
                    return negative ? -std::numeric_limits<double>::infinity()
                                    : std::numeric_limits<double>::infinity();
                }
                return negative ? -0.0 : 0.0;
            }

            [[nodiscard]] std::expected<Value, ParseError> parse_number() {
                const SourceLoc start = m_loc;
                const size_t start_pos = m_pos;
                while (!eof() && is_identifier_char(peek_cp())) {
                    advance();
                }
                const std::string_view raw = m_input.substr(start_pos, m_pos - start_pos);

                size_t i = 0;
                bool negative = false;
                if (i < raw.size() && (raw[i] == '+' || raw[i] == '-')) {
                    negative = (raw[i] == '-');
                    ++i;
                }

                auto parse_radix = [&](int base, auto is_digit) -> std::expected<Value, ParseError> {
                    i += 2;
                    if (i >= raw.size() || !is_digit(static_cast<unsigned char>(raw[i]))) {
                        return std::unexpected(
                            ParseError{.loc = start, .message = std::format("invalid number '{}'", raw)});
                    }
                    std::string cleaned;
                    cleaned.reserve(raw.size() - i + 1);
                    if (negative) {
                        cleaned.push_back('-');
                    }
                    for (; i < raw.size(); ++i) {
                        if (raw[i] == '_') {
                            continue;
                        }
                        if (!is_digit(static_cast<unsigned char>(raw[i]))) {
                            return std::unexpected(
                                ParseError{.loc = start, .message = std::format("invalid number '{}'", raw)});
                        }
                        cleaned.push_back(raw[i]);
                    }
                    int64_t val = 0;
                    const auto [ptr, ec] = std::from_chars(cleaned.data(), cleaned.data() + cleaned.size(), val, base);
                    if (ec == std::errc{} && ptr == cleaned.data() + cleaned.size()) {
                        return Value{.data = val, .type_annotation = std::nullopt, .loc = start};
                    }
                    if (ec != std::errc::result_out_of_range) {
                        return std::unexpected(
                            ParseError{.loc = start, .message = std::format("invalid number '{}'", raw)});
                    }
                    double d = 0.0;
                    if (base == 16) {
                        const auto [dptr, dec] =
                            std::from_chars(cleaned.data(), cleaned.data() + cleaned.size(), d, std::chars_format::hex);
                        if (dec == std::errc::result_out_of_range && dptr == cleaned.data() + cleaned.size()) {
                            d = negative ? -std::numeric_limits<double>::infinity()
                                         : std::numeric_limits<double>::infinity();
                        } else if (dec != std::errc{} || dptr != cleaned.data() + cleaned.size()) {
                            return std::unexpected(
                                ParseError{.loc = start, .message = std::format("invalid number '{}'", raw)});
                        }
                    } else {
                        const auto base_d = static_cast<double>(base);
                        for (size_t k = negative ? 1 : 0; k < cleaned.size(); ++k) {
                            d = (d * base_d) + static_cast<double>(cleaned[k] - '0');
                        }
                        if (negative) {
                            d = -d;
                        }
                    }
                    return Value{.data = d, .type_annotation = std::nullopt, .loc = start};
                };

                if (i + 1 < raw.size() && raw[i] == '0') {
                    if (raw[i + 1] == 'x') {
                        return parse_radix(16, is_hex_digit);
                    }
                    if (raw[i + 1] == 'o') {
                        return parse_radix(8, is_octal_digit);
                    }
                    if (raw[i + 1] == 'b') {
                        return parse_radix(2, is_binary_digit);
                    }
                }

                if (i >= raw.size() || !is_ascii_digit(static_cast<unsigned char>(raw[i]))) {
                    return std::unexpected(
                        ParseError{.loc = start, .message = std::format("invalid number '{}'", raw)});
                }

                std::string cleaned;
                cleaned.reserve(raw.size());
                if (negative) {
                    cleaned.push_back('-');
                }
                bool is_float = false;

                while (i < raw.size() && (is_ascii_digit(static_cast<unsigned char>(raw[i])) || raw[i] == '_')) {
                    if (raw[i] != '_') {
                        cleaned.push_back(raw[i]);
                    }
                    ++i;
                }
                if (i < raw.size() && raw[i] == '.') {
                    is_float = true;
                    cleaned.push_back('.');
                    ++i;
                    if (i >= raw.size() || !is_ascii_digit(static_cast<unsigned char>(raw[i]))) {
                        return std::unexpected(
                            ParseError{.loc = start, .message = std::format("invalid number '{}'", raw)});
                    }
                    while (i < raw.size() && (is_ascii_digit(static_cast<unsigned char>(raw[i])) || raw[i] == '_')) {
                        if (raw[i] != '_') {
                            cleaned.push_back(raw[i]);
                        }
                        ++i;
                    }
                }
                if (i < raw.size() && (raw[i] == 'e' || raw[i] == 'E')) {
                    is_float = true;
                    cleaned.push_back('e');
                    ++i;
                    if (i < raw.size() && (raw[i] == '+' || raw[i] == '-')) {
                        cleaned.push_back(raw[i]);
                        ++i;
                    }
                    if (i >= raw.size() || !is_ascii_digit(static_cast<unsigned char>(raw[i]))) {
                        return std::unexpected(
                            ParseError{.loc = start, .message = std::format("invalid number '{}'", raw)});
                    }
                    while (i < raw.size() && (is_ascii_digit(static_cast<unsigned char>(raw[i])) || raw[i] == '_')) {
                        if (raw[i] != '_') {
                            cleaned.push_back(raw[i]);
                        }
                        ++i;
                    }
                }
                if (i != raw.size()) {
                    return std::unexpected(
                        ParseError{.loc = start, .message = std::format("invalid number '{}'", raw)});
                }

                if (!is_float) {
                    int64_t val = 0;
                    const auto [ptr, ec] = std::from_chars(cleaned.data(), cleaned.data() + cleaned.size(), val, 10);
                    if (ec == std::errc{} && ptr == cleaned.data() + cleaned.size()) {
                        return Value{.data = val, .type_annotation = std::nullopt, .loc = start};
                    }
                    if (ec != std::errc::result_out_of_range) {
                        return std::unexpected(
                            ParseError{.loc = start, .message = std::format("invalid number '{}'", raw)});
                    }
                }

                auto d = parse_double_saturated(cleaned, raw, start, negative);
                if (!d) {
                    return std::unexpected(std::move(d.error()));
                }
                return Value{.data = *d, .type_annotation = std::nullopt, .loc = start};
            }

            [[nodiscard]] bool starts_number() const noexcept {
                if (eof()) {
                    return false;
                }
                const char32_t c0 = peek_cp();
                if (is_ascii_digit(c0)) {
                    return true;
                }
                if (c0 == '+' || c0 == '-') {
                    const char32_t c1 = peek_cp(1);
                    if (is_ascii_digit(c1)) {
                        return true;
                    }
                    if (c1 == '.') {
                        return is_ascii_digit(peek_cp(2));
                    }
                }
                if (c0 == '.') {
                    return is_ascii_digit(peek_cp(1));
                }
                return false;
            }

            [[nodiscard]] std::expected<Value, ParseError> parse_value() {
                const SourceLoc start = m_loc;
                auto type = parse_type_annotation();
                if (!type) {
                    return std::unexpected(std::move(type.error()));
                }

                if (eof()) {
                    return std::unexpected(ParseError{.loc = m_loc, .message = "expected value"});
                }
                if (peek_cp() == '(') {
                    return std::unexpected(ParseError{.loc = m_loc, .message = "unexpected second type annotation"});
                }

                std::expected<Value, ParseError> val = Value{};
                if (peek_cp() == '#') {
                    val = parse_keyword_or_raw_string();
                } else if (starts_with(R"(""")")) {
                    auto str = parse_multiline_quoted_string();
                    if (!str) {
                        return std::unexpected(std::move(str.error()));
                    }
                    val = Value{.data = std::move(*str), .type_annotation = std::nullopt, .loc = start};
                } else if (peek_cp() == '"') {
                    auto str = parse_quoted_string();
                    if (!str) {
                        return std::unexpected(std::move(str.error()));
                    }
                    val = Value{.data = std::move(*str), .type_annotation = std::nullopt, .loc = start};
                } else if (starts_number()) {
                    val = parse_number();
                } else {
                    auto id = parse_identifier();
                    if (!id) {
                        return std::unexpected(std::move(id.error()));
                    }
                    val = Value{.data = std::move(*id), .type_annotation = std::nullopt, .loc = start};
                }

                if (!val) {
                    return std::unexpected(std::move(val.error()));
                }
                val->type_annotation = std::move(*type);
                val->loc = start;
                return val;
            }

            [[nodiscard]] std::optional<ParseError> parse_child_block(std::vector<Node>& out, uint32_t depth) {
                if (depth >= max_nesting_depth) {
                    return ParseError{.loc = m_loc, .message = "maximum nesting depth exceeded"};
                }
                const SourceLoc open_loc = m_loc;
                advance();
                if (auto err = parse_nodes(out, /*in_children=*/true, depth + 1)) {
                    return err;
                }
                if (eof() || peek_cp() != '}') {
                    return ParseError{.loc = open_loc, .message = "unclosed '{' block"};
                }
                advance();
                return std::nullopt;
            }

            [[nodiscard]] std::expected<Node, ParseError> parse_node(uint32_t depth) {
                Node node;
                node.loc = m_loc;

                auto type = parse_type_annotation();
                if (!type) {
                    return std::unexpected(std::move(type.error()));
                }
                if (peek_cp() == '(') {
                    return std::unexpected(ParseError{.loc = m_loc, .message = "unexpected second type annotation"});
                }
                node.type_annotation = std::move(*type);

                auto name = parse_string();
                if (!name) {
                    return std::unexpected(std::move(name.error()));
                }
                node.name = std::move(*name);

                bool has_children = false;
                bool seen_any_children = false;
                while (!eof()) {
                    auto had_space = skip_node_space();
                    if (!had_space) {
                        return std::unexpected(std::move(had_space.error()));
                    }

                    if (eof() || peek_cp() == '}' || peek_cp() == ';' || is_newline(peek_cp())) {
                        break;
                    }
                    if (starts_with("//")) {
                        skip_line_comment();
                        break;
                    }

                    if (starts_with("/-")) {
                        const SourceLoc sd_loc = m_loc;
                        advance();
                        advance();
                        if (auto err = skip_linespace()) {
                            return std::unexpected(std::move(*err));
                        }
                        if (eof() || peek_cp() == '}' || peek_cp() == ';') {
                            return std::unexpected(ParseError{.loc = sd_loc, .message = "dangling slashdash '/-'"});
                        }
                        if (peek_cp() == '{') {
                            std::vector<Node> discarded;
                            if (auto err = parse_child_block(discarded, depth)) {
                                return std::unexpected(std::move(*err));
                            }
                            seen_any_children = true;
                            continue;
                        }
                        if (seen_any_children) {
                            return std::unexpected(ParseError{
                                .loc = m_loc,
                                .message = "unexpected argument or property after child block",
                            });
                        }
                        if (auto err = parse_prop_or_arg(node, /*discard=*/true)) {
                            return std::unexpected(std::move(*err));
                        }
                        continue;
                    }

                    if (peek_cp() == '{') {
                        if (has_children) {
                            return std::unexpected(
                                ParseError{.loc = m_loc, .message = "duplicate child block on node"});
                        }
                        if (auto err = parse_child_block(node.children, depth)) {
                            return std::unexpected(std::move(*err));
                        }
                        has_children = true;
                        seen_any_children = true;
                        continue;
                    }

                    if (seen_any_children) {
                        return std::unexpected(
                            ParseError{.loc = m_loc, .message = "expected end of node after child block"});
                    }
                    if (!*had_space) {
                        return std::unexpected(
                            ParseError{.loc = m_loc, .message = "whitespace required before argument or property"});
                    }
                    if (auto err = parse_prop_or_arg(node, /*discard=*/false)) {
                        return std::unexpected(std::move(*err));
                    }
                }

                if (peek_cp() == ';') {
                    advance();
                } else if (consume_newline()) {
                } else if (eof() || peek_cp() == '}') {
                } else {
                    return std::unexpected(ParseError{.loc = m_loc, .message = "expected end of node"});
                }
                return node;
            }

            [[nodiscard]] std::optional<ParseError> parse_prop_or_arg(Node& node, bool discard) {
                const SourceLoc entry_loc = m_loc;

                if (peek_cp() != '(' && !starts_number()) {
                    bool maybe_prop_key = false;
                    if (peek_cp() == '"' || peek_cp() == '#') {
                        const Cursor probe = save();
                        size_t hashes = 0;
                        while (!eof() && peek_cp() == '#') {
                            advance();
                            ++hashes;
                        }
                        maybe_prop_key = (hashes == 0 || peek_cp() == '"');
                        restore(probe);
                    } else if (is_identifier_char(peek_cp())) {
                        maybe_prop_key = true;
                    }

                    if (maybe_prop_key) {
                        auto key = parse_string();
                        if (!key) {
                            return std::move(key.error());
                        }
                        const Cursor after_key = save();
                        if (auto ns = skip_node_space(); !ns) {
                            return std::move(ns.error());
                        }
                        if (!eof() && peek_cp() == '=') {
                            advance();
                            if (auto ns = skip_node_space(); !ns) {
                                return std::move(ns.error());
                            }
                            auto val = parse_value();
                            if (!val) {
                                return std::move(val.error());
                            }
                            if (!discard) {
                                auto it = std::ranges::find_if(node.properties,
                                                               [&](const Property& p) { return p.key == *key; });
                                if (it != node.properties.end()) {
                                    it->value = std::move(*val);
                                    it->loc = entry_loc;
                                } else {
                                    node.properties.push_back(Property{
                                        .key = std::move(*key),
                                        .value = std::move(*val),
                                        .loc = entry_loc,
                                    });
                                }
                            }
                            return std::nullopt;
                        }
                        restore(after_key);
                        if (!discard) {
                            node.args.push_back(Value{
                                .data = std::move(*key),
                                .type_annotation = std::nullopt,
                                .loc = entry_loc,
                            });
                        }
                        return std::nullopt;
                    }
                }

                auto val = parse_value();
                if (!val) {
                    return std::move(val.error());
                }
                if (!discard) {
                    node.args.push_back(std::move(*val));
                }
                return std::nullopt;
            }

            [[nodiscard]] std::optional<ParseError> parse_nodes(std::vector<Node>& out, bool in_children,
                                                                uint32_t depth) {
                while (true) {
                    if (auto err = skip_linespace()) {
                        return err;
                    }
                    if (eof()) {
                        return std::nullopt;
                    }
                    if (peek_cp() == '}') {
                        if (in_children) {
                            return std::nullopt;
                        }
                        return ParseError{.loc = m_loc, .message = "unexpected '}'"};
                    }
                    if (peek_cp() == ';') {
                        return ParseError{.loc = m_loc, .message = "unexpected ';'"};
                    }
                    if (starts_with("/-")) {
                        const SourceLoc sd_loc = m_loc;
                        advance();
                        advance();
                        if (auto err = skip_linespace()) {
                            return err;
                        }
                        if (eof() || peek_cp() == '}' || peek_cp() == ';') {
                            return ParseError{.loc = sd_loc, .message = "dangling slashdash '/-'"};
                        }
                        auto ignored = parse_node(depth);
                        if (!ignored) {
                            return std::move(ignored.error());
                        }
                        continue;
                    }

                    auto node = parse_node(depth);
                    if (!node) {
                        return std::move(node.error());
                    }
                    out.push_back(std::move(*node));
                }
            }

            std::string_view m_input;
            size_t m_pos = 0;
            SourceLoc m_loc{};
        };

    }

    std::expected<Document, ParseError> parse(std::string_view input) {
        Parser parser(input);
        return parser.parse_document();
    }

}
