// SPDX-License-Identifier: GPL-2.0-or-later OR MIT
// Minimal JSON reader (enough for Raw Accel's settings.json).
#pragma once
#include <map>
#include <memory>
#include <string>
#include <vector>
#include <cstdlib>
#include <cstring>

namespace ocjson {

struct Value {
    enum Kind { Null, Bool, Number, String, Array, Object } kind = Null;
    bool b = false;
    std::string num;                 // raw number text (parsed exactly later)
    std::string str;
    std::vector<Value> arr;
    std::vector<std::pair<std::string, Value>> obj;
    const Value* get(const std::string& k) const {
        for (auto& kv : obj) if (kv.first == k) return &kv.second;
        return nullptr;
    }
};

struct Parser {
    const char* p;
    const char* end;
    std::string err;
    void ws() { while (p < end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) p++; }
    bool fail(const char* m) { if (err.empty()) err = m; return false; }
    bool str(std::string& out) {
        if (p >= end || *p != '"') return fail("expected string");
        p++;
        while (p < end && *p != '"') {
            if (*p == '\\') {
                p++;
                if (p >= end) return fail("bad escape");
                char c = *p++;
                switch (c) {
                case 'n': out += '\n'; break; case 't': out += '\t'; break; case 'r': out += '\r'; break;
                case 'b': out += '\b'; break; case 'f': out += '\f'; break;
                case 'u': { if (end - p < 4) return fail("bad \\u"); unsigned v = (unsigned)strtoul(std::string(p, 4).c_str(), nullptr, 16); p += 4; out += v < 0x80 ? (char)v : '?'; break; }
                default: out += c;
                }
            } else out += *p++;
        }
        if (p >= end) return fail("unterminated string");
        p++;
        return true;
    }
    bool value(Value& v) {
        ws();
        if (p >= end) return fail("unexpected end");
        if (*p == '{') {
            v.kind = Value::Object; p++; ws();
            if (p < end && *p == '}') { p++; return true; }
            for (;;) {
                ws(); std::string k; if (!str(k)) return false;
                ws(); if (p >= end || *p != ':') return fail("expected :"); p++;
                Value c; if (!value(c)) return false;
                v.obj.emplace_back(k, std::move(c));
                ws(); if (p < end && *p == ',') { p++; continue; }
                if (p < end && *p == '}') { p++; return true; }
                return fail("expected , or }");
            }
        }
        if (*p == '[') {
            v.kind = Value::Array; p++; ws();
            if (p < end && *p == ']') { p++; return true; }
            for (;;) {
                Value c; if (!value(c)) return false;
                v.arr.push_back(std::move(c));
                ws(); if (p < end && *p == ',') { p++; continue; }
                if (p < end && *p == ']') { p++; return true; }
                return fail("expected , or ]");
            }
        }
        if (*p == '"') { v.kind = Value::String; return str(v.str); }
        if (!strncmp(p, "true", 4)) { v.kind = Value::Bool; v.b = true; p += 4; return true; }
        if (!strncmp(p, "false", 5)) { v.kind = Value::Bool; v.b = false; p += 5; return true; }
        if (!strncmp(p, "null", 4)) { v.kind = Value::Null; p += 4; return true; }
        const char* s = p;
        while (p < end && (strchr("+-0123456789.eE", *p))) p++;
        if (s == p) return fail("unexpected character");
        v.kind = Value::Number; v.num.assign(s, p);
        return true;
    }
};

inline bool parse(const std::string& text, Value& out, std::string& err)
{
    Parser ps{ text.data(), text.data() + text.size(), "" };
    if (text.size() >= 3 && (unsigned char)text[0] == 0xEF) ps.p += 3;
    if (!ps.value(out)) { err = ps.err; return false; }
    return true;
}

} // namespace ocjson
