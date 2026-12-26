#pragma once

#ifdef __GNUC__
#pragma GCC diagnostic ignored "-Wmaybe-uninitialized"
#pragma GCC diagnostic ignored "-Wuninitialized"
#endif

// Minimal std-only JSON value type + parser + serializer.
// Supports: null, bool, number (double), string, array, object (key order preserved).
// Simplifications (documented): numbers stored as double (integers serialized
// without decimal point when integral); no NaN/Infinity; \uXXXX decoded to UTF-8;
// comments not supported; duplicate keys kept (last-wins not applied, order kept).

#include <algorithm>
#include <cstdio>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace riftfall::sgm::worldsim {

struct JsonValue;

using JsonArray = std::vector<JsonValue>;
using JsonObject = std::vector<std::pair<std::string, JsonValue>>;

struct JsonValue {
    using Storage = std::variant<std::monostate, bool, double, std::string, JsonArray, JsonObject>;
    Storage data;

    JsonValue() : data(std::monostate{}) {}
    JsonValue(std::nullptr_t) : data(std::monostate{}) {}
    JsonValue(bool b) : data(b) {}
    JsonValue(int v) : data(static_cast<double>(v)) {}
    JsonValue(long v) : data(static_cast<double>(v)) {}
    JsonValue(long long v) : data(static_cast<double>(v)) {}
    JsonValue(double v) : data(v) {}
    JsonValue(const char* s) : data(std::string(s)) {}
    JsonValue(const std::string& s) : data(s) {}
    JsonValue(JsonArray a) : data(std::move(a)) {}
    JsonValue(JsonObject o) : data(std::move(o)) {}

    bool is_null() const { return std::holds_alternative<std::monostate>(data); }
    bool is_bool() const { return std::holds_alternative<bool>(data); }
    bool is_number() const { return std::holds_alternative<double>(data); }
    bool is_string() const { return std::holds_alternative<std::string>(data); }
    bool is_array() const { return std::holds_alternative<JsonArray>(data); }
    bool is_object() const { return std::holds_alternative<JsonObject>(data); }

    bool as_bool(bool def = false) const {
        if (auto p = std::get_if<bool>(&data)) return *p;
        return def;
    }
    double as_number(double def = 0.0) const {
        if (auto p = std::get_if<double>(&data)) return *p;
        return def;
    }
    const std::string& as_string() const {
        static std::string empty;
        if (auto p = std::get_if<std::string>(&data)) return *p;
        return empty;
    }
    JsonArray& as_array() { return std::get<JsonArray>(data); }
    const JsonArray& as_array() const { return std::get<JsonArray>(data); }
    JsonObject& as_object() { return std::get<JsonObject>(data); }
    const JsonObject& as_object() const { return std::get<JsonObject>(data); }

    // Object helpers (preserve insertion order).
    JsonValue* find(const std::string& key) {
        if (!is_object()) return nullptr;
        for (auto& kv : as_object())
            if (kv.first == key) return &kv.second;
        return nullptr;
    }
    const JsonValue* find(const std::string& key) const {
        if (!is_object()) return nullptr;
        for (const auto& kv : as_object())
            if (kv.first == key) return &kv.second;
        return nullptr;
    }
    JsonValue get(const std::string& key, const JsonValue& def = JsonValue()) const {
        if (auto p = find(key)) return *p;
        return def;
    }
    void set(const std::string& key, const JsonValue& v) {
        if (!is_object()) { data = JsonObject{}; }
        for (auto& kv : as_object())
            if (kv.first == key) { kv.second = v; return; }
        as_object().push_back({key, v});
    }
    bool contains(const std::string& key) const { return find(key) != nullptr; }

    // Array helpers.
    void push_back(const JsonValue& v) {
        if (!is_array()) data = JsonArray{};
        as_array().push_back(v);
    }
    std::size_t size() const {
        if (is_array()) return as_array().size();
        if (is_object()) return as_object().size();
        if (is_string()) return as_string().size();
        return 0;
    }
};

// ---------- parsing ----------

namespace detail {

struct Parser {
    const std::string& s;
    std::size_t i = 0;
    Parser(const std::string& src) : s(src) {}

    void skipws() {
        while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i]))) ++i;
    }

    JsonValue parse() {
        skipws();
        JsonValue v = parseValue();
        skipws();
        if (i != s.size()) throw std::runtime_error("json: trailing garbage");
        return v;
    }

    JsonValue parseValue() {
        skipws();
        if (i >= s.size()) throw std::runtime_error("json: unexpected end");
        char c = s[i];
        if (c == '{') return parseObject();
        if (c == '[') return parseArray();
        if (c == '"') return parseString();
        if (c == 't' || c == 'f') return parseBool();
        if (c == 'n') return parseNull();
        return parseNumber();
    }

    JsonValue parseNull() {
        if (s.compare(i, 4, "null") == 0) { i += 4; return JsonValue(nullptr); }
        throw std::runtime_error("json: expected null");
    }

    JsonValue parseBool() {
        if (s.compare(i, 4, "true") == 0) { i += 4; return JsonValue(true); }
        if (s.compare(i, 5, "false") == 0) { i += 5; return JsonValue(false); }
        throw std::runtime_error("json: expected bool");
    }

    JsonValue parseString() {
        if (s[i] != '"') throw std::runtime_error("json: expected string");
        ++i;
        std::string out;
        while (i < s.size() && s[i] != '"') {
            char c = s[i++];
            if (c == '\\') {
                if (i >= s.size()) throw std::runtime_error("json: bad escape");
                char e = s[i++];
                switch (e) {
                    case '"': out += '"'; break;
                    case '\\': out += '\\'; break;
                    case '/': out += '/'; break;
                    case 'b': out += '\b'; break;
                    case 'f': out += '\f'; break;
                    case 'n': out += '\n'; break;
                    case 'r': out += '\r'; break;
                    case 't': out += '\t'; break;
                    case 'u': {
                        if (i + 4 > s.size()) throw std::runtime_error("json: bad unicode");
                        unsigned cp = 0;
                        for (int k = 0; k < 4; ++k) {
                            char h = s[i++];
                            cp <<= 4;
                            if (h >= '0' && h <= '9') cp |= (h - '0');
                            else if (h >= 'a' && h <= 'f') cp |= (h - 'a' + 10);
                            else if (h >= 'A' && h <= 'F') cp |= (h - 'A' + 10);
                            else throw std::runtime_error("json: bad hex");
                        }
                        // encode codepoint as UTF-8
                        if (cp < 0x80) {
                            out += static_cast<char>(cp);
                        } else if (cp < 0x800) {
                            out += static_cast<char>(0xC0 | (cp >> 6));
                            out += static_cast<char>(0x80 | (cp & 0x3F));
                        } else {
                            out += static_cast<char>(0xE0 | (cp >> 12));
                            out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
                            out += static_cast<char>(0x80 | (cp & 0x3F));
                        }
                        break;
                    }
                    default: throw std::runtime_error("json: unknown escape");
                }
            } else {
                out += c;
            }
        }
        if (i >= s.size()) throw std::runtime_error("json: unterminated string");
        ++i; // closing quote
        return JsonValue(out);
    }

    JsonValue parseNumber() {
        std::size_t start = i;
        while (i < s.size() && (std::isdigit(static_cast<unsigned char>(s[i])) || s[i] == '-' || s[i] == '+' ||
               s[i] == '.' || s[i] == 'e' || s[i] == 'E')) ++i;
        if (start == i) throw std::runtime_error("json: expected number");
        std::string tok = s.substr(start, i - start);
        size_t pos = 0;
        double v = std::stod(tok, &pos);
        if (pos != tok.size()) throw std::runtime_error("json: bad number");
        return JsonValue(v);
    }

    JsonValue parseArray() {
        JsonValue arr = JsonValue(JsonArray{});
        ++i; // [
        skipws();
        if (i < s.size() && s[i] == ']') { ++i; return arr; }
        while (true) {
            arr.as_array().push_back(parseValue());
            skipws();
            if (i < s.size() && s[i] == ',') { ++i; skipws(); continue; }
            if (i < s.size() && s[i] == ']') { ++i; break; }
            throw std::runtime_error("json: expected , or ]");
        }
        return arr;
    }

    JsonValue parseObject() {
        JsonValue obj = JsonValue(JsonObject{});
        ++i; // {
        skipws();
        if (i < s.size() && s[i] == '}') { ++i; return obj; }
        while (true) {
            skipws();
            if (i >= s.size() || s[i] != '"') throw std::runtime_error("json: expected key");
            JsonValue keyv = parseString();
            std::string key = keyv.as_string();
            skipws();
            if (i >= s.size() || s[i] != ':') throw std::runtime_error("json: expected :");
            ++i;
            JsonValue val = parseValue();
            obj.as_object().push_back({key, val});
            skipws();
            if (i < s.size() && s[i] == ',') { ++i; continue; }
            if (i < s.size() && s[i] == '}') { ++i; break; }
            throw std::runtime_error("json: expected , or }");
        }
        return obj;
    }
};

} // namespace detail

inline JsonValue parse(const std::string& text) {
    detail::Parser p(text);
    return p.parse();
}

// ---------- serialization ----------

namespace detail {

inline std::string escapeString(const std::string& s) {
    std::string out;
    out += '"';
    for (unsigned char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                    out += buf;
                } else {
                    out += static_cast<char>(c);
                }
        }
    }
    out += '"';
    return out;
}

inline void dumpImpl(const JsonValue& v, std::string& out, int indent, int level) {
    if (v.is_null()) { out += "null"; return; }
    if (v.is_bool()) { out += v.as_bool() ? "true" : "false"; return; }
    if (v.is_number()) {
        double d = v.as_number();
        if (std::isfinite(d) == false) { out += "null"; return; }
        if (d == std::floor(d) && std::fabs(d) < 1e15) {
            out += std::to_string(static_cast<long long>(d));
        } else {
            // trim trailing zeros
            std::string t = std::to_string(d);
            // remove unnecessary? keep as is
            out += t;
        }
        return;
    }
    if (v.is_string()) { out += escapeString(v.as_string()); return; }
    if (v.is_array()) {
        const auto& a = v.as_array();
        if (a.empty()) { out += "[]"; return; }
        if (indent < 0) {
            out += '[';
            for (std::size_t k = 0; k < a.size(); ++k) {
                if (k) out += ',';
                dumpImpl(a[k], out, indent, level + 1);
            }
            out += ']';
            return;
        }
        out += "[\n";
        for (std::size_t k = 0; k < a.size(); ++k) {
            out += std::string((level + 1) * indent, ' ');
            dumpImpl(a[k], out, indent, level + 1);
            if (k + 1 < a.size()) out += ',';
            out += '\n';
        }
        out += std::string(level * indent, ' ');
        out += ']';
        return;
    }
    if (v.is_object()) {
        const auto& o = v.as_object();
        if (o.empty()) { out += "{}"; return; }
        if (indent < 0) {
            out += '{';
            for (std::size_t k = 0; k < o.size(); ++k) {
                if (k) out += ',';
                out += escapeString(o[k].first);
                out += ':';
                dumpImpl(o[k].second, out, indent, level + 1);
            }
            out += '}';
            return;
        }
        out += "{\n";
        for (std::size_t k = 0; k < o.size(); ++k) {
            out += std::string((level + 1) * indent, ' ');
            out += escapeString(o[k].first);
            out += ": ";
            dumpImpl(o[k].second, out, indent, level + 1);
            if (k + 1 < o.size()) out += ',';
            out += '\n';
        }
        out += std::string(level * indent, ' ');
        out += '}';
        return;
    }
    out += "null";
}

} // namespace detail

inline std::string dump(const JsonValue& v, int indent = -1) {
    std::string out;
    detail::dumpImpl(v, out, indent, 0);
    return out;
}

} // namespace riftfall::sgm::worldsim