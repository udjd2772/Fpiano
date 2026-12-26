#include "Core/Json.h"
#include <charconv>
#include <cstdint>
#include <cmath>
#include <cstdio>

namespace sfim {

const Json& Json::operator[](const std::string& key) const {
    static const Json null;
    const auto it = members.find(key);
    return it == members.end() ? null : it->second;
}

static void writeString(const std::string& s, std::string& out) {
    out += '"';
    for (const unsigned char c : s) {
        if (c == '"' || c == '\\') { out += '\\'; out += static_cast<char>(c); }
        else if (c < 0x20) { char b[8]; std::snprintf(b, sizeof b, "\\u%04x", c); out += b; }
        else out += static_cast<char>(c);
    }
    out += '"';
}

void Json::write(std::string& out) const {
    switch (type) {
        case Type::Null: out += "null"; break;
        case Type::Bool: out += boolean ? "true" : "false"; break;
        case Type::Number: {
            char b[40];
            const auto r = std::to_chars(b, b + sizeof b, std::isfinite(number) ? number : 0.0,
                                         std::chars_format::general, 9);
            out.append(b, r.ptr);
            break;
        }
        case Type::String: writeString(text, out); break;
        case Type::Array:
            out += '[';
            for (size_t i = 0; i < items.size(); ++i) { if (i) out += ','; items[i].write(out); }
            out += ']';
            break;
        case Type::Object: {
            out += '{';
            bool first = true;
            for (const auto& [k, v] : members) {
                if (!first) out += ',';
                first = false;
                writeString(k, out); out += ':'; v.write(out);
            }
            out += '}';
            break;
        }
    }
}

std::string Json::dump() const { std::string s; write(s); return s; }

namespace {
struct Parser {
    const std::string& s;
    size_t i = 0;
    std::string error;
    int depth = 0;

    void skip() { while (i < s.size() && (s[i] == ' ' || s[i] == '\n' || s[i] == '\r' || s[i] == '\t')) ++i; }
    bool fail(const char* m) { if (error.empty()) error = std::string(m) + " at byte " + std::to_string(i); return false; }
    bool eat(char c) { skip(); if (i < s.size() && s[i] == c) { ++i; return true; } return false; }

    bool hex4(uint32_t& value) {
        if (i + 4 > s.size()) return fail("short unicode escape");
        value = 0;
        for (int n = 0; n < 4; ++n) {
            const unsigned char c = static_cast<unsigned char>(s[i++]);
            uint32_t digit = 0;
            if (c >= '0' && c <= '9') digit = c - '0';
            else if (c >= 'a' && c <= 'f') digit = c - 'a' + 10;
            else if (c >= 'A' && c <= 'F') digit = c - 'A' + 10;
            else return fail("invalid unicode escape");
            value = (value << 4) | digit;
        }
        return true;
    }

    static void appendUtf8(std::string& out, uint32_t cp) {
        if (cp <= 0x7F) out += static_cast<char>(cp);
        else if (cp <= 0x7FF) {
            out += static_cast<char>(0xC0u | (cp >> 6));
            out += static_cast<char>(0x80u | (cp & 0x3Fu));
        } else if (cp <= 0xFFFF) {
            out += static_cast<char>(0xE0u | (cp >> 12));
            out += static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu));
            out += static_cast<char>(0x80u | (cp & 0x3Fu));
        } else {
            out += static_cast<char>(0xF0u | (cp >> 18));
            out += static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu));
            out += static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu));
            out += static_cast<char>(0x80u | (cp & 0x3Fu));
        }
    }

    bool string(std::string& out) {
        if (!eat('"')) return fail("expected string");
        while (i < s.size()) {
            const unsigned char c = static_cast<unsigned char>(s[i++]);
            if (c == '"') return true;
            if (c < 0x20) return fail("unescaped control character in string");
            if (c != '\\') { out += static_cast<char>(c); continue; }
            if (i >= s.size()) return fail("unterminated escape");
            const char e = s[i++];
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
                    uint32_t cp = 0;
                    if (!hex4(cp)) return false;
                    if (cp >= 0xD800 && cp <= 0xDBFF) {
                        if (i + 2 > s.size() || s[i] != '\\' || s[i + 1] != 'u')
                            return fail("high surrogate without low surrogate");
                        i += 2;
                        uint32_t low = 0;
                        if (!hex4(low)) return false;
                        if (low < 0xDC00 || low > 0xDFFF) return fail("invalid low surrogate");
                        cp = 0x10000u + ((cp - 0xD800u) << 10) + (low - 0xDC00u);
                    } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                        return fail("unpaired low surrogate");
                    }
                    appendUtf8(out, cp);
                    break;
                }
                default: return fail("invalid string escape");
            }
        }
        return fail("unterminated string");
    }

    bool number(Json& out) {
        const size_t begin = i;
        if (i < s.size() && s[i] == '-') ++i;
        if (i >= s.size()) return fail("bad number");
        if (s[i] == '0') {
            ++i;
            if (i < s.size() && s[i] >= '0' && s[i] <= '9') return fail("leading zero in number");
        } else if (s[i] >= '1' && s[i] <= '9') {
            do { ++i; } while (i < s.size() && s[i] >= '0' && s[i] <= '9');
        } else {
            return fail("bad number");
        }
        if (i < s.size() && s[i] == '.') {
            ++i;
            const size_t digits = i;
            while (i < s.size() && s[i] >= '0' && s[i] <= '9') ++i;
            if (i == digits) return fail("fraction requires digits");
        }
        if (i < s.size() && (s[i] == 'e' || s[i] == 'E')) {
            ++i;
            if (i < s.size() && (s[i] == '+' || s[i] == '-')) ++i;
            const size_t digits = i;
            while (i < s.size() && s[i] >= '0' && s[i] <= '9') ++i;
            if (i == digits) return fail("exponent requires digits");
        }
        double d = 0.0;
        const auto r = std::from_chars(s.data() + begin, s.data() + i, d, std::chars_format::general);
        if (r.ec != std::errc() || r.ptr != s.data() + i || !std::isfinite(d))
            return fail("number is out of range");
        out = Json(d);
        return true;
    }

    bool value(Json& out) {
        skip();
        if (i >= s.size()) return fail("unexpected end");
        if (++depth > 64) { --depth; return fail("nesting too deep"); }
        const char c = s[i];
        bool ok = true;
        if (c == '{') {
            ++i; out = Json::object();
            if (!eat('}')) {
                do {
                    std::string k; Json v;
                    if (!string(k) || !(eat(':') || fail("expected ':'")) || !value(v)) { --depth; return false; }
                    out.set(k, std::move(v));
                } while (eat(','));
                ok = eat('}') || fail("expected '}'");
            }
        } else if (c == '[') {
            ++i; out = Json::array();
            if (!eat(']')) {
                do {
                    Json v;
                    if (!value(v)) { --depth; return false; }
                    out.push(std::move(v));
                } while (eat(','));
                ok = eat(']') || fail("expected ']'");
            }
        } else if (c == '"') {
            std::string t; ok = string(t); out = Json(std::move(t));
        } else if (s.compare(i, 4, "true") == 0) { i += 4; out = Json(true); }
        else if (s.compare(i, 5, "false") == 0) { i += 5; out = Json(false); }
        else if (s.compare(i, 4, "null") == 0) { i += 4; out = Json(); }
        else ok = number(out);
        --depth;
        return ok;
    }
};
} // namespace

bool Json::parse(const std::string& source, Json& out, std::string& error) {
    Parser p{source, 0, {}, 0};
    Json parsed;
    if (!p.value(parsed)) { error = p.error; return false; }
    p.skip();
    if (p.i != source.size()) { error = "trailing data"; return false; }
    out = std::move(parsed);
    error.clear();
    return true;
}

} // namespace sfim
