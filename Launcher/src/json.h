// SPDX-License-Identifier: GPL-3.0-or-later
// Minimal JSON reader: enough for Thunderstore listings and manifest.json. Not a validator.
#pragma once
#include <stdlib.h>
#include <string>
#include <utility>
#include <vector>

struct Json {
    enum Type { Null, Bool, Num, Str, Arr, Obj } type = Null;
    double num = 0;
    std::string str;
    std::vector<Json> arr;
    std::vector<std::pair<std::string, Json>> obj;

    const Json *get(const char *key) const {
        for (auto &kv : obj)
            if (kv.first == key)
                return &kv.second;
        return nullptr;
    }
    std::string s(const char *key) const {
        const Json *j = get(key);
        return j && j->type == Str ? j->str : "";
    }
    double n(const char *key) const {
        const Json *j = get(key);
        return j && j->type == Num ? j->num : 0;
    }
    bool b(const char *key) const {
        const Json *j = get(key);
        return j && j->type == Bool && j->num != 0;
    }
};

class JsonParser {
  public:
    // Returns false on malformed input (depth is capped so hostile data cannot exhaust the stack).
    static bool parse(const std::string &text, Json &out) {
        JsonParser p{text.c_str(), text.c_str() + text.size()};
        return p.value(out, 0) && (p.ws(), true);
    }

  private:
    const char *p, *e;
    JsonParser(const char *a, const char *b) : p(a), e(b) {}
    void ws() {
        while (p < e && (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t'))
            p++;
    }
    bool lit(const char *w) {
        size_t n = 0;
        while (w[n])
            n++;
        if ((size_t)(e - p) < n)
            return false;
        for (size_t i = 0; i < n; i++)
            if (p[i] != w[i])
                return false;
        p += n;
        return true;
    }
    static void utf8(std::string &o, unsigned c) {
        if (c < 0x80)
            o += (char)c;
        else if (c < 0x800) {
            o += (char)(0xC0 | (c >> 6));
            o += (char)(0x80 | (c & 63));
        } else {
            o += (char)(0xE0 | (c >> 12));
            o += (char)(0x80 | ((c >> 6) & 63));
            o += (char)(0x80 | (c & 63));
        }
    }
    bool str(std::string &o) {
        if (p >= e || *p != '"')
            return false;
        p++;
        while (p < e && *p != '"') {
            if (*p != '\\') {
                o += *p++;
                continue;
            }
            if (++p >= e)
                return false;
            switch (*p++) {
            case 'n': o += '\n'; break;
            case 't': o += '\t'; break;
            case 'r': o += '\r'; break;
            case 'b': o += '\b'; break;
            case 'f': o += '\f'; break;
            case 'u': {
                if (e - p < 4)
                    return false;
                char h[5] = {p[0], p[1], p[2], p[3], 0};
                utf8(o, (unsigned)strtoul(h, nullptr, 16)); // surrogate pairs are left as two code points
                p += 4;
                break;
            }
            default: o += p[-1];
            }
        }
        if (p >= e)
            return false;
        p++;
        return true;
    }
    bool value(Json &j, int depth) {
        if (depth > 64)
            return false;
        ws();
        if (p >= e)
            return false;
        if (*p == '{') {
            p++;
            j.type = Json::Obj;
            ws();
            if (p < e && *p == '}') {
                p++;
                return true;
            }
            for (;;) {
                ws();
                std::string k;
                if (!str(k))
                    return false;
                ws();
                if (p >= e || *p++ != ':')
                    return false;
                j.obj.emplace_back(std::move(k), Json());
                if (!value(j.obj.back().second, depth + 1))
                    return false;
                ws();
                if (p < e && *p == ',') {
                    p++;
                    continue;
                }
                if (p < e && *p == '}') {
                    p++;
                    return true;
                }
                return false;
            }
        }
        if (*p == '[') {
            p++;
            j.type = Json::Arr;
            ws();
            if (p < e && *p == ']') {
                p++;
                return true;
            }
            for (;;) {
                j.arr.emplace_back();
                if (!value(j.arr.back(), depth + 1))
                    return false;
                ws();
                if (p < e && *p == ',') {
                    p++;
                    continue;
                }
                if (p < e && *p == ']') {
                    p++;
                    return true;
                }
                return false;
            }
        }
        if (*p == '"') {
            j.type = Json::Str;
            return str(j.str);
        }
        if (lit("true")) { j.type = Json::Bool; j.num = 1; return true; }
        if (lit("false")) { j.type = Json::Bool; j.num = 0; return true; }
        if (lit("null")) { j.type = Json::Null; return true; }
        char *end;
        j.num = strtod(p, &end);
        if (end == p)
            return false;
        j.type = Json::Num;
        p = end;
        return true;
    }
};
