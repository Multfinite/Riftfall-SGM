#pragma once

// W17 / C1 — deterministic std-only YAML SUBSET parser -> ParamValue AST.
//
// HEADER-ONLY, std-only (no yaml-cpp, no flecs). The noise core deliberately
// carries no YAML library (noise_stack_ast.hpp); this file is the Milestone-1
// literal file loader for the map configs (tests/fixtures/noise/*.yaml).
//
// SUPPORTED SUBSET [G] (exactly what the parser accepts; everything else is a
// hard error carrying the 1-based line number):
//   - Block mappings: `key: value` or `key:` followed by an indented block.
//     Nested blocks MUST be indented deeper than the parent key (an
//     indentless sequence under a key, e.g. `a:\n- x`, is NOT supported).
//   - Block sequences: `- value`, `- key: value` (inline mapping element with
//     continuation keys at the column of `key`), `- - x` / `- ` followed by
//     an indented nested block/sequence. Empty item (`-` alone) => Null.
//   - Flow mappings `{a: b, c: [..]}` and flow sequences `[a, b, {..}]`,
//     nested in each other and mixed into block values; trailing comma is
//     allowed; flow collections are single-line (an unclosed flow is an
//     error).
//   - Scalars:
//       * null: `~`, `null` (also `Null`, `NULL`), empty value => Null;
//       * bool: `true` / `false` (lowercase only);
//       * numbers: decimal integer `[-+]?[0-9]+`, hexadecimal integer
//         `[-+]?0[xX][0-9a-fA-F]+`, float
//         `[-+]?(\d+\.\d*|\.\d+|\d+)([eE][-+]?\d+)?` (dot or exponent
//         required for a float). Every number is stored as ParamValue::number
//         (IEEE-754 binary64); integers are range-checked against uint64
//         during parsing and converted through double. See the [G] precision
//         note on uint64 below. Non-finite literals (`.inf`, `.nan`) are NOT
//         numbers here — they stay plain strings.
//       * plain strings (anything else), `"double quoted"` with escapes
//         `\" \\ \n \t \r`, `'single quoted'` with `''` -> `'`.
//   - Comments: `#` outside quotes, either at the start of a line or preceded
//     by a space/tab. `a#b` is a plain scalar containing '#'.
//   - Blank lines, CRLF line endings, optional UTF-8 BOM, optional `---`
//     document start (at column 0, before content; an inline `--- {..}` is
//     accepted as the same line's content).
//   - Empty / comment-only document => ParamValue::null().
//
// NOT SUPPORTED (explicit error with line, never silently guessed):
//   - tabs in leading indentation;
//   - anchors/aliases `&` / `*`, tags `!`, block scalars `|` / `>`;
//   - duplicate mapping keys (block or flow);
//   - inconsistent indentation (dedent to an unknown level, an indented line
//     after an inline scalar/flow value, mixing '-' items into a mapping);
//   - garbage after a quoted scalar or a flow collection;
//   - unclosed flow collections / quotes, unknown escape sequences;
//   - `key: a: b` (mapping value inside a plain scalar), explicit `?` keys;
//   - `---` after content, top-level content indented off column 0;
//   - out-of-range integer literals, non-finite/overflowing floats.
//
// DETERMINISM: maps are ParamValue::Map (std::map<std::string, ...>, bytewise
// sorted by key); sequences keep source order; parsing is a pure function of
// the input bytes (no locale: numbers are parsed with std::from_chars).
//
// [G] uint64 precision note: ParamValue stores every number as double
// (noise_stack_ast.hpp). Integer literals up to 2^53 (9007199254740992) are
// exact; larger uint64 literals are rounded to the nearest binary64 value by
// the double conversion, and a literal whose rounded value reaches 2^64
// (e.g. 0xFFFFFFFFFFFFFFFF) is rejected by the MapConfig loader as out of
// uint64 range. The fixture seeds/salts (0x100, 0x200, 0xCAFE) are exact.
//
// API:
//   core::Result<ParamValue> parseYamlSubset(std::string_view text);
//   core::Result<ParamValue> loadYamlFile(const std::string& path);
//   core::Result<ParamValue> loadYamlFile(const std::filesystem::path& path);
//   core::Result<ParamValue> loadYamlFile(const char* path);  // disambiguator

#include "riftfall/sgm/core/result.hpp"
#include "riftfall/sgm/noise/noise_stack_ast.hpp"

#include <charconv>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace riftfall::sgm::noise::yaml_subset {

namespace detail {

// Internal-only error carrier caught at the parseYamlSubset boundary; the
// public API reports errors as core::Result<T> values, never escapes.
struct ParseError {
    int line = 0;
    std::string message;
};

[[noreturn]] inline void fail(int line, std::string msg) {
    throw ParseError{line, std::move(msg)};
}

inline std::string_view trimLeft(std::string_view s) {
    std::size_t i = 0;
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) ++i;
    return s.substr(i);
}

inline std::string_view trimRight(std::string_view s) {
    std::size_t n = s.size();
    while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r')) --n;
    return s.substr(0, n);
}

inline std::string_view trim(std::string_view s) { return trimRight(trimLeft(s)); }

inline bool isDigit(char c) { return c >= '0' && c <= '9'; }

inline bool isHexDigit(char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

// Scan a single- or double-quoted scalar starting at s[pos] == quote.
// On success `pos` points just past the closing quote and `out` (when
// non-null) receives the decoded string.
inline bool scanQuoted(std::string_view s, std::size_t& pos, std::string* out,
                       std::string& err) {
    if (pos >= s.size() || (s[pos] != '"' && s[pos] != '\'')) {
        err = "expected a quoted scalar";
        return false;
    }
    const char q = s[pos++];
    if (q == '\'') {
        while (pos < s.size()) {
            const char c = s[pos++];
            if (c == '\'') {
                if (pos < s.size() && s[pos] == '\'') {
                    if (out) out->push_back('\'');
                    ++pos;
                    continue;
                }
                return true;
            }
            if (out) out->push_back(c);
        }
        err = "unclosed single-quoted string";
        return false;
    }
    while (pos < s.size()) {
        const char c = s[pos++];
        if (c == '"') return true;
        if (c == '\\') {
            if (pos >= s.size()) {
                err = "unclosed double-quoted string";
                return false;
            }
            const char e = s[pos++];
            char decoded = 0;
            switch (e) {
                case '"': decoded = '"'; break;
                case '\\': decoded = '\\'; break;
                case 'n': decoded = '\n'; break;
                case 't': decoded = '\t'; break;
                case 'r': decoded = '\r'; break;
                default:
                    err = std::string("unsupported escape sequence '\\") + e + "'";
                    return false;
            }
            if (out) out->push_back(decoded);
            continue;
        }
        if (out) out->push_back(c);
    }
    err = "unclosed double-quoted string";
    return false;
}

// Remove a trailing `#` comment (outside quotes, preceded by whitespace or at
// the start of the fragment) and trailing whitespace.
inline std::string_view stripComment(std::string_view s) {
    bool inSingle = false;
    bool inDouble = false;
    for (std::size_t i = 0; i < s.size(); ++i) {
        const char c = s[i];
        if (inDouble) {
            if (c == '\\') {
                ++i;
                continue;
            }
            if (c == '"') inDouble = false;
            continue;
        }
        if (inSingle) {
            if (c == '\'') {
                if (i + 1 < s.size() && s[i + 1] == '\'') {
                    ++i;
                    continue;
                }
                inSingle = false;
            }
            continue;
        }
        if (c == '"') {
            inDouble = true;
            continue;
        }
        if (c == '\'') {
            inSingle = true;
            continue;
        }
        if (c == '#' && (i == 0 || s[i - 1] == ' ' || s[i - 1] == '\t')) {
            return trimRight(s.substr(0, i));
        }
    }
    return trimRight(s);
}

inline bool matchHexLit(std::string_view t) {
    std::size_t i = 0;
    if (i < t.size() && (t[i] == '+' || t[i] == '-')) ++i;
    if (i + 2 >= t.size()) return false;
    if (t[i] != '0' || (t[i + 1] != 'x' && t[i + 1] != 'X')) return false;
    for (std::size_t j = i + 2; j < t.size(); ++j) {
        if (!isHexDigit(t[j])) return false;
    }
    return true;
}

inline bool matchDecInt(std::string_view t) {
    if (t.empty()) return false;
    std::size_t i = 0;
    if (t[i] == '+' || t[i] == '-') ++i;
    if (i >= t.size()) return false;
    for (; i < t.size(); ++i) {
        if (!isDigit(t[i])) return false;
    }
    return true;
}

inline bool matchFloatLit(std::string_view t) {
    if (t.empty()) return false;
    std::size_t i = 0;
    if (t[i] == '+' || t[i] == '-') ++i;
    std::size_t intDigits = 0;
    while (i < t.size() && isDigit(t[i])) {
        ++i;
        ++intDigits;
    }
    std::size_t fracDigits = 0;
    bool hasDot = false;
    if (i < t.size() && t[i] == '.') {
        hasDot = true;
        ++i;
        while (i < t.size() && isDigit(t[i])) {
            ++i;
            ++fracDigits;
        }
    }
    if (intDigits == 0 && fracDigits == 0) return false;
    bool hasExp = false;
    if (i < t.size() && (t[i] == 'e' || t[i] == 'E')) {
        hasExp = true;
        ++i;
        if (i < t.size() && (t[i] == '+' || t[i] == '-')) ++i;
        std::size_t expDigits = 0;
        while (i < t.size() && isDigit(t[i])) {
            ++i;
            ++expDigits;
        }
        if (expDigits == 0) return false;
    }
    if (i != t.size()) return false;
    return hasDot || hasExp;
}

// Accumulate an unsigned integer magnitude with overflow detection.
inline bool parseU64Digits(std::string_view digits, int base, std::uint64_t& out) {
    if (digits.empty()) return false;
    std::uint64_t v = 0;
    constexpr std::uint64_t kMax = ~std::uint64_t{0};
    for (char c : digits) {
        int d = 0;
        if (c >= '0' && c <= '9') d = c - '0';
        else if (c >= 'a' && c <= 'f') d = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') d = c - 'A' + 10;
        else return false;
        if (d >= base) return false;
        const std::uint64_t ub = static_cast<std::uint64_t>(base);
        const std::uint64_t ud = static_cast<std::uint64_t>(d);
        if (v > (kMax - ud) / ub) return false;
        v = v * ub + ud;
    }
    out = v;
    return true;
}

inline ParamValue parsePlainScalar(std::string_view tok, int line) {
    if (tok.empty()) return ParamValue::null();
    if (tok == "~" || tok == "null" || tok == "Null" || tok == "NULL")
        return ParamValue::null();
    if (tok == "true") return ParamValue::boolean(true);
    if (tok == "false") return ParamValue::boolean(false);

    if (matchHexLit(tok)) {
        const bool neg = tok[0] == '-';
        const std::size_t start = (tok[0] == '+' || tok[0] == '-') ? 1 : 0;
        std::uint64_t mag = 0;
        if (!parseU64Digits(tok.substr(start + 2), 16, mag))
            fail(line, "integer literal out of range: '" + std::string(tok) + "'");
        double v = static_cast<double>(mag);
        if (neg) v = -v;
        return ParamValue::number(v);
    }
    if (matchDecInt(tok)) {
        const bool neg = tok[0] == '-';
        const std::size_t start = (tok[0] == '+' || tok[0] == '-') ? 1 : 0;
        std::uint64_t mag = 0;
        if (!parseU64Digits(tok.substr(start), 10, mag))
            fail(line, "integer literal out of range: '" + std::string(tok) + "'");
        double v = static_cast<double>(mag);
        if (neg) v = -v;
        return ParamValue::number(v);
    }
    if (matchFloatLit(tok)) {
        std::string_view t = tok;
        if (!t.empty() && t[0] == '+') t.remove_prefix(1);
        double v = 0.0;
        const char* first = t.data();
        const char* last = t.data() + t.size();
        const auto res = std::from_chars(first, last, v);
        if (res.ec != std::errc() || res.ptr != last)
            fail(line, "number out of range or malformed: '" + std::string(tok) + "'");
        if (!std::isfinite(v))
            fail(line, "number must be finite: '" + std::string(tok) + "'");
        return ParamValue::number(v);
    }
    return ParamValue::string(std::string(tok));
}

// Single-line flow collection parser.
class FlowParser {
public:
    FlowParser(std::string_view text, int line) : s_(text), line_(line) {}

    ParamValue parseTop() {
        skipSpaces();
        ParamValue v = parseNode();
        skipSpaces();
        if (p_ < s_.size()) fail(line_, "unexpected trailing content after flow value");
        return v;
    }

private:
    std::string_view s_;
    std::size_t p_ = 0;
    int line_;

    void skipSpaces() {
        while (p_ < s_.size() && (s_[p_] == ' ' || s_[p_] == '\t')) ++p_;
    }
    bool eof() const { return p_ >= s_.size(); }
    char peek() const { return s_[p_]; }

    std::string parseQuotedString() {
        skipSpaces();
        if (eof() || (peek() != '"' && peek() != '\''))
            fail(line_, "expected a quoted string in flow collection");
        std::string out;
        std::string err;
        std::string_view sub = s_.substr(p_);
        std::size_t pos = 0;
        if (!scanQuoted(sub, pos, &out, err)) fail(line_, err);
        p_ += pos;
        return out;
    }

    ParamValue parseNode() {
        skipSpaces();
        if (eof()) fail(line_, "unexpected end of flow collection");
        const char c = peek();
        if (c == '{') return parseMap();
        if (c == '[') return parseSeq();
        if (c == '"' || c == '\'') return ParamValue::string(parseQuotedString());
        if (c == '&' || c == '*')
            fail(line_, "anchors and aliases ('&', '*') are not supported");
        if (c == '!') fail(line_, "tags ('!') are not supported");
        if (c == '|' || c == '>')
            fail(line_, "block scalars ('|', '>') are not supported");
        if (c == ',' || c == ']' || c == '}')
            fail(line_, std::string("unexpected '") + c + "' in flow collection");
        return parsePlain();
    }

    ParamValue parsePlain() {
        const std::size_t start = p_;
        while (p_ < s_.size() && s_[p_] != ',' && s_[p_] != ']' && s_[p_] != '}')
            ++p_;
        const std::string_view tok = trim(s_.substr(start, p_ - start));
        if (tok.empty()) fail(line_, "empty value in flow collection");
        if (tok.back() == ':' || tok.find(": ") != std::string_view::npos)
            fail(line_, "mapping values are not allowed in flow scalar");
        if (tok[0] == '-' && (tok.size() == 1 || tok[1] == ' '))
            fail(line_, "unexpected sequence indicator in flow scalar");
        return parsePlainScalar(tok, line_);
    }

    ParamValue parseMap() {
        ++p_;  // '{'
        ParamValue::Map m;
        skipSpaces();
        if (eof()) fail(line_, "unclosed flow mapping ('{')");
        if (peek() == '}') {
            ++p_;
            return ParamValue::map(std::move(m));
        }
        while (true) {
            skipSpaces();
            if (eof()) fail(line_, "unclosed flow mapping ('{')");
            if (peek() == '}') {  // trailing comma
                ++p_;
                break;
            }
            std::string key;
            if (peek() == '"' || peek() == '\'') {
                key = parseQuotedString();
                if (key.empty()) fail(line_, "empty key in flow mapping");
            } else {
                const std::size_t start = p_;
                while (p_ < s_.size() && s_[p_] != ':' && s_[p_] != ',' &&
                       s_[p_] != '}' && s_[p_] != '[' && s_[p_] != '{')
                    ++p_;
                if (eof() || peek() != ':')
                    fail(line_, "expected ':' in flow mapping");
                const std::string_view k = trim(s_.substr(start, p_ - start));
                if (k.empty()) fail(line_, "empty key in flow mapping");
                if (k[0] == '&' || k[0] == '*')
                    fail(line_, "anchors and aliases ('&', '*') are not supported");
                if (k[0] == '!') fail(line_, "tags ('!') are not supported");
                if (k[0] == '|' || k[0] == '>')
                    fail(line_, "block scalars ('|', '>') are not supported");
                key.assign(k);
            }
            skipSpaces();
            if (eof() || peek() != ':')
                fail(line_, "expected ':' after flow mapping key");
            ++p_;
            skipSpaces();
            if (eof()) fail(line_, "unclosed flow mapping ('{')");
            ParamValue val;
            if (peek() == ',' || peek() == '}') {
                val = ParamValue::null();
            } else {
                val = parseNode();
            }
            if (!m.emplace(key, std::move(val)).second)
                fail(line_, "duplicate key '" + key + "'");
            skipSpaces();
            if (eof()) fail(line_, "unclosed flow mapping ('{')");
            if (peek() == ',') {
                ++p_;
                continue;
            }
            if (peek() == '}') {
                ++p_;
                break;
            }
            fail(line_, "expected ',' or '}' in flow mapping");
        }
        return ParamValue::map(std::move(m));
    }

    ParamValue parseSeq() {
        ++p_;  // '['
        ParamValue::Sequence seq;
        skipSpaces();
        if (eof()) fail(line_, "unclosed flow sequence ('[')");
        if (peek() == ']') {
            ++p_;
            return ParamValue::sequence(std::move(seq));
        }
        while (true) {
            skipSpaces();
            if (eof()) fail(line_, "unclosed flow sequence ('[')");
            if (peek() == ']') {  // trailing comma
                ++p_;
                break;
            }
            if (peek() == ',') fail(line_, "empty entry in flow sequence");
            seq.push_back(parseNode());
            skipSpaces();
            if (eof()) fail(line_, "unclosed flow sequence ('[')");
            if (peek() == ',') {
                ++p_;
                continue;
            }
            if (peek() == ']') {
                ++p_;
                break;
            }
            fail(line_, "expected ',' or ']' in flow sequence");
        }
        return ParamValue::sequence(std::move(seq));
    }
};

struct BLine {
    int line = 0;
    int indent = 0;
    std::string content;
};

// Split a block mapping entry `key: rest`. Returns false when the content is
// not a mapping entry (flow / quoted scalar / plain scalar without a `: `
// separator). Throws ParseError for an empty key or an unsupported key form.
inline bool splitMappingEntry(std::string_view content, std::string& keyOut,
                              std::string_view& restOut, int line) {
    if (content.empty()) return false;
    const char c0 = content[0];
    if (c0 == '{' || c0 == '[') return false;
    if (c0 == '"' || c0 == '\'') {
        std::size_t pos = 0;
        std::string key;
        std::string err;
        if (!scanQuoted(content, pos, &key, err)) {
            // Surface the unclosed-quote error from the inline parser instead.
            return false;
        }
        std::size_t p = pos;
        while (p < content.size() && content[p] == ' ') ++p;
        if (p < content.size() && content[p] == ':' &&
            (p + 1 == content.size() || content[p + 1] == ' ')) {
            keyOut = std::move(key);
            restOut = trimLeft(content.substr(p + 1));
            return true;
        }
        return false;
    }
    if (c0 == '&' || c0 == '*' || c0 == '!' || c0 == '|' || c0 == '>') return false;
    for (std::size_t i = 0; i < content.size(); ++i) {
        if (content[i] == ':' && (i + 1 == content.size() || content[i + 1] == ' ')) {
            const std::string_view k = trimRight(content.substr(0, i));
            if (k.empty()) fail(line, "empty mapping key");
            if (k[0] == '&' || k[0] == '*' || k[0] == '!' || k[0] == '|' || k[0] == '>')
                fail(line, "unsupported YAML feature in mapping key (anchor/tag/block scalar)");
            if (k[0] == '[' || k[0] == '{' || k[0] == ',' || k[0] == ']' || k[0] == '}')
                fail(line, "invalid mapping key");
            keyOut = std::string(k);
            restOut = trimLeft(content.substr(i + 1));
            return true;
        }
    }
    return false;
}

class BlockParser {
public:
    explicit BlockParser(std::vector<BLine> lines) : lines_(std::move(lines)) {}

    ParamValue parseDocument() {
        if (lines_.empty()) return ParamValue::null();
        if (lines_.front().indent != 0)
            fail(lines_.front().line, "top-level content must start at column 0");
        ParamValue v = parseBlock(0);
        if (idx_ < lines_.size()) fail(lines_[idx_].line, "unexpected content");
        return v;
    }

private:
    std::vector<BLine> lines_;
    std::size_t idx_ = 0;

    static bool isSeqLine(std::string_view s) {
        return s == "-" || (s.size() >= 2 && s[0] == '-' && s[1] == ' ');
    }

    ParamValue parseBlock(int indent) {
        if (idx_ >= lines_.size()) return ParamValue::null();
        if (lines_[idx_].indent != indent)
            fail(lines_[idx_].line, "inconsistent indentation");
        if (isSeqLine(lines_[idx_].content)) return parseSequence(indent);
        std::string key;
        std::string_view rest;
        if (splitMappingEntry(lines_[idx_].content, key, rest, lines_[idx_].line))
            return parseMapping(indent);
        const BLine ln = lines_[idx_];
        ++idx_;
        ParamValue v = parseInline(ln.content, ln.line);
        if (idx_ < lines_.size() && lines_[idx_].indent >= indent)
            fail(lines_[idx_].line, "unexpected indented content after value");
        return v;
    }

    ParamValue parseSequence(int indent) {
        ParamValue::Sequence seq;
        while (idx_ < lines_.size() && lines_[idx_].indent == indent) {
            BLine& ln = lines_[idx_];
            if (!isSeqLine(ln.content))
                fail(ln.line, "expected a '- ' sequence item or matching indentation");
            std::size_t p = 1;
            while (p < ln.content.size() && ln.content[p] == ' ') ++p;
            std::string rest = ln.content.substr(p);
            const int newIndent = indent + static_cast<int>(p);
            if (rest.empty()) {
                ++idx_;
                if (idx_ < lines_.size() && lines_[idx_].indent > indent)
                    seq.push_back(parseBlock(lines_[idx_].indent));
                else
                    seq.push_back(ParamValue::null());
            } else {
                ln.content = std::move(rest);
                ln.indent = newIndent;
                seq.push_back(parseBlock(newIndent));
            }
        }
        if (idx_ < lines_.size() && lines_[idx_].indent > indent)
            fail(lines_[idx_].line, "inconsistent indentation");
        return ParamValue::sequence(std::move(seq));
    }

    ParamValue parseMapping(int indent) {
        ParamValue::Map map;
        while (idx_ < lines_.size() && lines_[idx_].indent == indent) {
            BLine& ln = lines_[idx_];
            if (isSeqLine(ln.content))
                fail(ln.line, "unexpected sequence item inside mapping");
            std::string key;
            std::string_view rest;
            if (!splitMappingEntry(ln.content, key, rest, ln.line))
                fail(ln.line, "expected 'key: value' mapping entry");
            const int line = ln.line;
            ++idx_;
            ParamValue val;
            if (rest.empty()) {
                if (idx_ < lines_.size() && lines_[idx_].indent > indent)
                    val = parseBlock(lines_[idx_].indent);
                else
                    val = ParamValue::null();
            } else {
                val = parseInline(rest, line);
                if (idx_ < lines_.size() && lines_[idx_].indent > indent)
                    fail(lines_[idx_].line, "unexpected indented content after value");
            }
            const std::string keyCopy = key;
            if (!map.emplace(std::move(key), std::move(val)).second)
                fail(line, "duplicate key '" + keyCopy + "'");
        }
        if (idx_ < lines_.size() && lines_[idx_].indent > indent)
            fail(lines_[idx_].line, "inconsistent indentation");
        return ParamValue::map(std::move(map));
    }

    ParamValue parseInline(std::string_view text, int line) {
        const std::string_view t = trim(text);
        if (t.empty()) return ParamValue::null();
        const char c = t[0];
        if (c == '{' || c == '[') {
            FlowParser fp(t, line);
            return fp.parseTop();
        }
        if (c == '"' || c == '\'') {
            std::size_t pos = 0;
            std::string out;
            std::string err;
            if (!scanQuoted(t, pos, &out, err)) fail(line, err);
            if (!trim(t.substr(pos)).empty())
                fail(line, "unexpected trailing content after quoted scalar");
            return ParamValue::string(std::move(out));
        }
        if (c == '&' || c == '*')
            fail(line, "anchors and aliases ('&', '*') are not supported");
        if (c == '!') fail(line, "tags ('!') are not supported");
        if (c == '|' || c == '>')
            fail(line, "block scalars ('|', '>') are not supported");
        if (c == ',' || c == ']' || c == '}')
            fail(line, std::string("unexpected '") + c + "'");
        if (c == '?' && (t.size() == 1 || t[1] == ' '))
            fail(line, "explicit keys ('?') are not supported");
        if (c == '-' && (t.size() == 1 || t[1] == ' '))
            fail(line, "unexpected sequence indicator '-'");
        if (t.back() == ':' || t.find(": ") != std::string_view::npos)
            fail(line, "mapping values are not allowed in plain scalar");
        return parsePlainScalar(t, line);
    }
};

}  // namespace detail

// Parse a YAML-subset document into a ParamValue (see the file header for the
// exact supported subset and [G] decisions). Errors are Result failures of the
// form "yaml_subset: line N: <message>".
inline core::Result<ParamValue> parseYamlSubset(std::string_view text) {
    using R = core::Result<ParamValue>;
    try {
        if (text.size() >= 3 &&
            static_cast<unsigned char>(text[0]) == 0xEF &&
            static_cast<unsigned char>(text[1]) == 0xBB &&
            static_cast<unsigned char>(text[2]) == 0xBF) {
            text.remove_prefix(3);
        }
        std::vector<detail::BLine> lines;
        int lineNo = 0;
        bool sawContent = false;
        std::size_t pos = 0;
        while (pos < text.size()) {
            const std::size_t nl = text.find('\n', pos);
            std::string_view raw;
            if (nl == std::string_view::npos) {
                raw = text.substr(pos);
                pos = text.size();
            } else {
                raw = text.substr(pos, nl - pos);
                pos = nl + 1;
            }
            ++lineNo;
            if (!raw.empty() && raw.back() == '\r') raw.remove_suffix(1);

            std::size_t i = 0;
            bool tabInIndent = false;
            while (i < raw.size() && (raw[i] == ' ' || raw[i] == '\t')) {
                if (raw[i] == '\t') tabInIndent = true;
                ++i;
            }
            const std::string_view afterIndent = raw.substr(i);
            if (afterIndent.empty()) continue;          // blank line
            if (afterIndent[0] == '#') continue;        // comment-only line
            if (tabInIndent) detail::fail(lineNo, "tab character in indentation");
            const int indent = static_cast<int>(i);
            std::string_view content = detail::stripComment(afterIndent);
            content = detail::trimRight(content);
            if (content.empty()) continue;

            // Optional document start marker '---' (column 0, before content).
            if (content.size() >= 3 && content.substr(0, 3) == "---" &&
                (content.size() == 3 || content[3] == ' ')) {
                if (indent != 0)
                    detail::fail(lineNo, "document marker '---' must start at column 0");
                if (sawContent)
                    detail::fail(lineNo, "unexpected document start '---' after content");
                content = detail::trimLeft(content.substr(3));
                if (content.empty()) continue;
            }

            lines.push_back(detail::BLine{lineNo, indent, std::string(content)});
            sawContent = true;
        }
        detail::BlockParser parser(std::move(lines));
        ParamValue v = parser.parseDocument();
        return R::success(std::move(v));
    } catch (const detail::ParseError& e) {
        return R::failure("yaml_subset: line " + std::to_string(e.line) + ": " +
                          e.message);
    }
}

namespace detail {

inline core::Result<ParamValue> parseStream(std::ifstream& in,
                                            const std::string& display) {
    std::ostringstream ss;
    ss << in.rdbuf();
    if (in.bad()) {
        return core::Result<ParamValue>::failure(
            "yaml_subset: failed to read file '" + display + "'");
    }
    return parseYamlSubset(ss.str());
}

}  // namespace detail

// Read and parse a YAML-subset file. IO errors are Result failures.
inline core::Result<ParamValue> loadYamlFile(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return core::Result<ParamValue>::failure(
            "yaml_subset: cannot open file '" + path + "'");
    }
    return detail::parseStream(in, path);
}

// Disambiguates string literals between the std::string and fs::path overloads.
inline core::Result<ParamValue> loadYamlFile(const char* path) {
    return loadYamlFile(std::string(path != nullptr ? path : ""));
}

inline core::Result<ParamValue> loadYamlFile(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return core::Result<ParamValue>::failure(
            "yaml_subset: cannot open file '" + path.string() + "'");
    }
    return detail::parseStream(in, path.string());
}

}  // namespace riftfall::sgm::noise::yaml_subset
