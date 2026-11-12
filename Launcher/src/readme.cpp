// SPDX-License-Identifier: GPL-3.0-or-later
#include "readme.h"
#include "json.h"

#include <algorithm>
#include <string.h>

namespace readme {

static bool starts(const std::string &s, size_t at, const char *p) { return s.compare(at, strlen(p), p) == 0; }

std::string ascii(const std::string &s) {
    std::string o;
    for (unsigned char c : s) {
        if (c >= 0xC0)
            o += '?';
        else if (c < 0x80)
            o += (char)(c < 0x20 ? ' ' : c);
    }
    return o;
}

std::string url(const std::string &owner, const std::string &name, const std::string &version) {
    return "https://thunderstore.io/api/experimental/package/" + owner + "/" + name + "/" + version + "/readme/";
}

bool parse_answer(const std::string &json, std::string &md) {
    Json j;
    if (!JsonParser::parse(json, j) || j.type != Json::Obj)
        return false;
    md = j.s("markdown");
    return true;
}

// One line's inline markdown as plain text.
static std::string plain_inline(const std::string &line) {
    std::string out;
    for (size_t i = 0; i < line.size();) {
        char c = line[i];
        bool image = c == '!' && i + 1 < line.size() && line[i + 1] == '[';
        if (image || c == '[') {
            size_t open = i + (image ? 1 : 0), close = line.find(']', open);
            if (close != std::string::npos && close + 1 < line.size() && line[close + 1] == '(') {
                size_t end = line.find(')', close + 2);
                if (end != std::string::npos) {
                    if (!image)
                        out += plain_inline(line.substr(open + 1, close - open - 1));
                    i = end + 1;
                    continue;
                }
            }
        }
        if (c == '<') {
            size_t end = line.find('>', i + 1);
            if (end != std::string::npos) {
                std::string in = line.substr(i + 1, end - i - 1);
                if (in.compare(0, 8, "https://") == 0 || in.compare(0, 7, "http://") == 0)
                    out += in;
                i = end + 1;
                continue;
            }
        }
        if (c == '&') {
            static const struct { const char *name; char v; } ent[] = {
                {"&amp;", '&'}, {"&lt;", '<'}, {"&gt;", '>'}, {"&quot;", '"'}, {"&#39;", '\''}, {"&nbsp;", ' '}};
            bool done = false;
            for (auto &e : ent)
                if (starts(line, i, e.name)) {
                    out += e.v;
                    i += strlen(e.name);
                    done = true;
                    break;
                }
            if (done)
                continue;
        }
        if (c == '`') { i++; continue; }
        if ((c == '*' || c == '_' || c == '~') && i + 1 < line.size() && line[i + 1] == c) { i += 2; continue; }
        if (c == '*') { i++; continue; }
        if (c == '\\' && i + 1 < line.size() && strchr("\\`*_{}[]()#+-.!<>|~", line[i + 1])) {
            out += line[i + 1];
            i += 2;
            continue;
        }
        out += (unsigned char)c < 0x20 ? ' ' : c;
        i++;
    }
    size_t first = out.find_first_not_of(' ');
    if (first == std::string::npos)
        return "";
    return out.substr(first, out.find_last_not_of(' ') - first + 1);
}

Doc lines(const std::string &markdown, size_t max_lines) {
    Doc out;
    bool fenced = false;
    auto add = [&](Line::Kind kind, std::string text) {
        if (kind == Line::Gap && (out.lines.empty() || out.lines.back().kind == Line::Gap))
            return;
        if (text.size() > 2000)
            text.resize(2000);
        out.lines.push_back({kind, ascii(text)});
    };
    for (size_t at = 0; at <= markdown.size();) {
        if (out.lines.size() >= max_lines) {
            out.cut = markdown.find_first_not_of(" \t\r\n", std::min(at, markdown.size())) != std::string::npos;
            break;
        }
        size_t end = std::min(markdown.find('\n', at), markdown.size());
        std::string line = markdown.substr(at, end - at);
        at = end + 1;
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        size_t indent = std::min(line.find_first_not_of(" \t"), line.size());
        std::string body = line.substr(indent);
        if (body.compare(0, 3, "```") == 0 || body.compare(0, 3, "~~~") == 0) {
            fenced = !fenced;
            continue;
        }
        if (fenced) {
            add(Line::Code, line);
            continue;
        }
        if (body.empty()) {
            add(Line::Gap, "");
            continue;
        }
        if (body.size() >= 3 && strchr("-*_=", body[0]) &&
            body.find_first_not_of(std::string(1, body[0]) + " ") == std::string::npos) {
            add(Line::Rule, "");
            continue;
        }
        if (body[0] == '#') {
            size_t level = std::min(body.find_first_not_of('#'), body.size());
            if (level <= 6 && (level == body.size() || body[level] == ' ')) {
                std::string t = body.substr(level);
                while (!t.empty() && (t.back() == '#' || t.back() == ' '))
                    t.pop_back();
                std::string p = plain_inline(t);
                if (!p.empty())
                    add(Line::Heading, p);
                continue;
            }
        }
        if (body.size() >= 2 && strchr("-*+", body[0]) && body[1] == ' ') {
            std::string p = plain_inline(body.substr(2));
            if (!p.empty())
                add(Line::Bullet, p);
            continue;
        }
        std::string t = body;
        while (!t.empty() && t[0] == '>') {
            t.erase(0, t[1] == ' ' ? 2 : 1);
        }
        if (!t.empty() && t[0] == '|') {
            if (t.find_first_not_of("|-: ") == std::string::npos)
                continue;
            std::string row;
            for (size_t cell = 1; cell < t.size();) {
                size_t bar = std::min(t.find('|', cell), t.size());
                std::string p = plain_inline(t.substr(cell, bar - cell));
                if (!p.empty())
                    row += (row.empty() ? "" : "   ") + p;
                cell = bar + 1;
            }
            if (!row.empty())
                add(Line::Text, row);
            continue;
        }
        std::string p = plain_inline(t);
        if (!p.empty())
            add(Line::Text, p);
    }
    while (!out.lines.empty() && out.lines.back().kind == Line::Gap)
        out.lines.pop_back();
    return out;
}

} // namespace readme
