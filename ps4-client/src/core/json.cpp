#include "json.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace op {

static const Json kNull;

const Json& Json::At(size_t i) const { return (type_ == Array && i < arr_.size()) ? arr_[i] : kNull; }

const Json& Json::operator[](const std::string& key) const {
    if (type_ == Object)
        for (auto& m : obj_)
            if (m.first == key) return m.second;
    return kNull;
}

bool Json::Has(const std::string& key) const {
    if (type_ != Object) return false;
    for (auto& m : obj_) if (m.first == key) return true;
    return false;
}

Json& Json::Set(const std::string& key, Json v) {
    if (type_ != Object) { *this = MakeObject(); }
    for (auto& m : obj_) if (m.first == key) { m.second = std::move(v); return *this; }
    obj_.emplace_back(key, std::move(v));
    return *this;
}

Json& Json::Push(Json v) {
    if (type_ != Array) { *this = MakeArray(); }
    arr_.push_back(std::move(v));
    return *this;
}

namespace {

struct Parser {
    const std::string& s;
    size_t i = 0;
    std::string err;
    int maxDepth;

    Parser(const std::string& text, int depth) : s(text), maxDepth(depth) {}

    bool Fail(const char* msg) {
        if (err.empty()) { char buf[96]; snprintf(buf, sizeof buf, "%s at offset %zu", msg, i); err = buf; }
        return false;
    }
    void Ws() { while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == '\r')) i++; }

    static void AppendUtf8(std::string& o, uint32_t cp) {
        if (cp < 0x80) o += (char)cp;
        else if (cp < 0x800) { o += (char)(0xC0 | (cp >> 6)); o += (char)(0x80 | (cp & 0x3F)); }
        else if (cp < 0x10000) { o += (char)(0xE0 | (cp >> 12)); o += (char)(0x80 | ((cp >> 6) & 0x3F)); o += (char)(0x80 | (cp & 0x3F)); }
        else { o += (char)(0xF0 | (cp >> 18)); o += (char)(0x80 | ((cp >> 12) & 0x3F)); o += (char)(0x80 | ((cp >> 6) & 0x3F)); o += (char)(0x80 | (cp & 0x3F)); }
    }
    bool Hex4(uint32_t& v) {
        if (i + 4 > s.size()) return Fail("truncated \\u escape");
        v = 0;
        for (int k = 0; k < 4; k++) {
            char c = s[i++]; v <<= 4;
            if (c >= '0' && c <= '9') v |= c - '0';
            else if (c >= 'a' && c <= 'f') v |= c - 'a' + 10;
            else if (c >= 'A' && c <= 'F') v |= c - 'A' + 10;
            else return Fail("bad \\u escape");
        }
        return true;
    }
    bool String(std::string& out) {
        if (s[i] != '"') return Fail("expected string");
        i++;
        while (i < s.size()) {
            unsigned char c = (unsigned char)s[i++];
            if (c == '"') return true;
            if (c < 0x20) return Fail("control character in string");
            if (c != '\\') { out += (char)c; continue; }
            if (i >= s.size()) break;
            char e = s[i++];
            switch (e) {
                case '"': out += '"'; break; case '\\': out += '\\'; break; case '/': out += '/'; break;
                case 'b': out += '\b'; break; case 'f': out += '\f'; break; case 'n': out += '\n'; break;
                case 'r': out += '\r'; break; case 't': out += '\t'; break;
                case 'u': {
                    uint32_t cp;
                    if (!Hex4(cp)) return false;
                    if (cp >= 0xD800 && cp < 0xDC00) {
                        if (i + 1 < s.size() && s[i] == '\\' && s[i + 1] == 'u') {
                            i += 2; uint32_t lo;
                            if (!Hex4(lo)) return false;
                            if (lo < 0xDC00 || lo > 0xDFFF) return Fail("bad surrogate pair");
                            cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                        } else return Fail("lone surrogate");
                    } else if (cp >= 0xDC00 && cp <= 0xDFFF) return Fail("lone surrogate");
                    AppendUtf8(out, cp);
                    break;
                }
                default: return Fail("bad escape");
            }
        }
        return Fail("unterminated string");
    }
    bool Value(Json& out, int depth) {
        if (depth > maxDepth) return Fail("nesting too deep");
        Ws();
        if (i >= s.size()) return Fail("unexpected end");
        char c = s[i];
        if (c == '{') {
            i++; out = Json::MakeObject(); Ws();
            if (i < s.size() && s[i] == '}') { i++; return true; }
            for (;;) {
                Ws(); std::string key;
                if (i >= s.size() || !String(key)) return Fail("expected object key");
                Ws();
                if (i >= s.size() || s[i++] != ':') return Fail("expected ':'");
                Json v;
                if (!Value(v, depth + 1)) return false;
                out.Set(key, std::move(v));
                Ws();
                if (i >= s.size()) return Fail("unterminated object");
                if (s[i] == ',') { i++; continue; }
                if (s[i] == '}') { i++; return true; }
                return Fail("expected ',' or '}'");
            }
        }
        if (c == '[') {
            i++; out = Json::MakeArray(); Ws();
            if (i < s.size() && s[i] == ']') { i++; return true; }
            for (;;) {
                Json v;
                if (!Value(v, depth + 1)) return false;
                out.Push(std::move(v));
                Ws();
                if (i >= s.size()) return Fail("unterminated array");
                if (s[i] == ',') { i++; continue; }
                if (s[i] == ']') { i++; return true; }
                return Fail("expected ',' or ']'");
            }
        }
        if (c == '"') { std::string str; if (!String(str)) return false; out = Json::MakeString(std::move(str)); return true; }
        if (!s.compare(i, 4, "true")) { i += 4; out = Json::MakeBool(true); return true; }
        if (!s.compare(i, 5, "false")) { i += 5; out = Json::MakeBool(false); return true; }
        if (!s.compare(i, 4, "null")) { i += 4; out = Json(); return true; }
        if (c == '-' || (c >= '0' && c <= '9')) {
            size_t st = i; bool isInt = true;
            if (s[i] == '-') i++;
            if (i >= s.size() || !(s[i] >= '0' && s[i] <= '9')) return Fail("bad number");
            if (s[i] == '0') i++; else while (i < s.size() && s[i] >= '0' && s[i] <= '9') i++;
            if (i < s.size() && s[i] == '.') { isInt = false; i++; if (i >= s.size() || !(s[i] >= '0' && s[i] <= '9')) return Fail("bad number"); while (i < s.size() && s[i] >= '0' && s[i] <= '9') i++; }
            if (i < s.size() && (s[i] == 'e' || s[i] == 'E')) { isInt = false; i++; if (i < s.size() && (s[i] == '+' || s[i] == '-')) i++; if (i >= s.size() || !(s[i] >= '0' && s[i] <= '9')) return Fail("bad number"); while (i < s.size() && s[i] >= '0' && s[i] <= '9') i++; }
            std::string tok = s.substr(st, i - st);
            double d = strtod(tok.c_str(), nullptr);
            if (!std::isfinite(d)) return Fail("number out of range");
            if (isInt && tok.size() <= 18) out = Json::MakeInt(strtoll(tok.c_str(), nullptr, 10));
            else out = Json::MakeDouble(d);
            return true;
        }
        return Fail("unexpected character");
    }
};

}  // namespace

bool Json::Parse(const std::string& text, Json& out, std::string& err, int maxDepth) {
    Parser p(text, maxDepth);
    // Skip UTF-8 BOM.
    if (text.size() >= 3 && (unsigned char)text[0] == 0xEF && (unsigned char)text[1] == 0xBB && (unsigned char)text[2] == 0xBF) p.i = 3;
    Json v;
    if (!p.Value(v, 0)) { err = p.err; return false; }
    p.Ws();
    if (p.i != text.size()) { p.Fail("trailing data"); err = p.err; return false; }
    out = std::move(v);
    return true;
}

static void Escape(std::string& o, const std::string& s) {
    o += '"';
    for (unsigned char c : s) {
        switch (c) {
            case '"': o += "\\\""; break; case '\\': o += "\\\\"; break; case '\n': o += "\\n"; break;
            case '\r': o += "\\r"; break; case '\t': o += "\\t"; break;
            default:
                if (c < 0x20) { char b[8]; snprintf(b, sizeof b, "\\u%04x", c); o += b; } else o += (char)c;
        }
    }
    o += '"';
}

void Json::DumpTo(std::string& o, bool pretty, int lvl) const {
    auto nl = [&](int l) { if (pretty) { o += '\n'; o.append((size_t)l * 2, ' '); } };
    switch (type_) {
        case Null: o += "null"; break;
        case Bool: o += bool_ ? "true" : "false"; break;
        case Number: { char b[40]; if (isInt_) snprintf(b, sizeof b, "%lld", (long long)int_); else snprintf(b, sizeof b, "%.17g", num_); o += b; break; }
        case String: Escape(o, str_); break;
        case Array:
            o += '[';
            for (size_t k = 0; k < arr_.size(); k++) { if (k) o += ','; nl(lvl + 1); arr_[k].DumpTo(o, pretty, lvl + 1); }
            if (!arr_.empty()) nl(lvl);
            o += ']'; break;
        case Object:
            o += '{';
            for (size_t k = 0; k < obj_.size(); k++) { if (k) o += ','; nl(lvl + 1); Escape(o, obj_[k].first); o += pretty ? ": " : ":"; obj_[k].second.DumpTo(o, pretty, lvl + 1); }
            if (!obj_.empty()) nl(lvl);
            o += '}'; break;
    }
}

std::string Json::Dump(bool pretty) const { std::string o; DumpTo(o, pretty, 0); return o; }

}  // namespace op
