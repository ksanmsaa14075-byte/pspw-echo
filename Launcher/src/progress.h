// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <atomic>
#include <functional>
#include <string>

// frac < 0 means "no known fraction" (spinner).
using Progress = std::function<void(const std::string &msg, float frac)>;
using Cancel = std::atomic<bool>;
