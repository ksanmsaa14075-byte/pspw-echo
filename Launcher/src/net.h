// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "progress.h"
#include <string>

namespace net {
bool init(std::string &err);
void set_verify_tls(bool on); // off: the SSL callback accepts any certificate (Settings toggle, default on)
// GET `url` (redirects followed). Into `mem` when `file` is empty, else into `file`.
// `range` (e.g. "bytes=0-4095") asks for part of the body; the server must answer 206.
bool get(const std::string &url, std::string *mem, const std::string &file, const Cancel &cancel,
         const Progress &prog, std::string &err, const char *range = nullptr);
// POST `body` as application/octet-stream; the answer goes to `reply`.
bool post(const std::string &url, const std::string &body, std::string &reply, const Cancel &cancel, std::string &err);
} // namespace net
