#pragma once

#include <stdint.h>

namespace Controller {
namespace Input {

typedef enum Button {
    BUTTON_SELECT = (1 << 0),
    BUTTON_L3 = (1 << 1),
    BUTTON_R3 = (1 << 2),
    BUTTON_START = (1 << 3),
    BUTTON_UP = (1 << 4),
    BUTTON_RIGHT = (1 << 5),
    BUTTON_DOWN = (1 << 6),
    BUTTON_LEFT = (1 << 7),
    BUTTON_L2 = (1 << 8),
    BUTTON_R2 = (1 << 9),
    BUTTON_L1 = (1 << 10),
    BUTTON_R1 = (1 << 11),
    BUTTON_TRIANGLE = (1 << 12),
    BUTTON_CIRCLE = (1 << 13),
    BUTTON_CROSS = (1 << 14),
    BUTTON_SQUARE = (1 << 15)
} Button;

class ControllerContext {
public:
    uint32_t buttons;
    uint8_t lx, ly, rx, ry;
    uint8_t l2, r2;

    ControllerContext()
        : buttons(0), lx(128), ly(128), rx(128), ry(128), l2(0), r2(0) {}

    bool isButtonDown(uint32_t /*port*/, uint32_t mask) const {
        return (buttons & mask) == mask;
    }

    static float stickAxis(uint8_t v) {
        return ((float)v - 128.0f) / 128.0f;
    }

    float getLeftStickX(uint32_t /*port*/) const { return stickAxis(lx); }
    float getLeftStickY(uint32_t /*port*/) const { return stickAxis(ly); }
    float getRightStickX(uint32_t /*port*/) const { return stickAxis(rx); }
    float getRightStickY(uint32_t /*port*/) const { return stickAxis(ry); }
};

extern ControllerContext g_pad;

} // namespace Input
} // namespace Controller
