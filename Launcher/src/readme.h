// SPDX-License-Identifier: GPL-3.0-or-later
// Thunderstore README -> plain lines (port of ReSkate's thunderstore::readme_lines).
#pragma once
#include <string>
#include <vector>

namespace readme {
struct Line {
    enum Kind { Text, Heading, Bullet, Code, Rule, Gap } kind = Text;
    std::string text;
};
struct Doc {
    std::vector<Line> lines;
    bool cut = false; // more text was left out (max_lines)
};
// /api/experimental/package/<owner>/<name>/<version>/readme/
std::string url(const std::string &owner, const std::string &name, const std::string &version);
// The "markdown" field of that answer; false when the JSON is unreadable. `md` is empty when the package has no README.
bool parse_answer(const std::string &json, std::string &md);
// One entry a line; markdown marks, images and HTML removed, links keep their text. ASCII only (the font has no more).
Doc lines(const std::string &markdown, size_t max_lines = 400);
// UTF-8 -> ASCII: each multibyte character becomes one '?'.
std::string ascii(const std::string &s);
} // namespace readme
