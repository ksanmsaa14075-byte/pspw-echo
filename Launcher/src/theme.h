// SPDX-License-Identifier: GPL-3.0-or-later
// Colours shared by the home / settings / info screens (same values as main.cpp's palette).
#pragma once
#include "gfx.h"
namespace theme {
// skate. launcher theme, same values as ui.h (ui::BG ...).
const Color BG = {9, 11, 15}, PANEL = {26, 26, 26}, SEL = {8, 44, 82}, ACCENT = {1, 131, 255}, TEXT = {236, 239, 244},
            DIM = {128, 137, 151}, OK = {46, 184, 92}, WARN = {255, 177, 11}, BAD = {255, 92, 92};
}
