// SPDX-License-Identifier: GPL-3.0-or-later
#include "ime.h"

#include <orbis/CommonDialog.h>
#include <orbis/ImeDialog.h>
#include <orbis/Sysmodule.h>
#include <orbis/UserService.h>
#include <orbis/libkernel.h>
#include <string.h>

namespace ime {

static void (*g_idle)();
void set_idle(void (*fn)()) { g_idle = fn; }

// The system dialog works in UTF-16 (2-byte units) although the toolchain headers say wchar_t (4 bytes).
static std::u16string to_utf16(const std::string &s) {
    std::u16string o;
    for (size_t i = 0; i < s.size();) {
        unsigned char c = s[i];
        unsigned cp = c, n = 0;
        if (c >= 0xF0) { cp = c & 7; n = 3; }
        else if (c >= 0xE0) { cp = c & 15; n = 2; }
        else if (c >= 0xC0) { cp = c & 31; n = 1; }
        i++;
        for (; n && i < s.size(); n--, i++)
            cp = (cp << 6) | (s[i] & 63);
        if (cp >= 0x10000) {
            cp -= 0x10000;
            o += (char16_t)(0xD800 + (cp >> 10));
            o += (char16_t)(0xDC00 + (cp & 0x3FF));
        } else
            o += (char16_t)cp;
    }
    return o;
}

static std::string to_utf8(const char16_t *u) {
    std::string o;
    for (size_t i = 0; u[i]; i++) {
        unsigned cp = u[i];
        if (cp >= 0xD800 && cp < 0xDC00 && u[i + 1] >= 0xDC00 && u[i + 1] < 0xE000)
            cp = 0x10000 + ((cp - 0xD800) << 10) + (u[++i] - 0xDC00);
        if (cp < 0x80) o += (char)cp;
        else if (cp < 0x800) { o += (char)(0xC0 | cp >> 6); o += (char)(0x80 | (cp & 63)); }
        else if (cp < 0x10000) { o += (char)(0xE0 | cp >> 12); o += (char)(0x80 | (cp >> 6 & 63)); o += (char)(0x80 | (cp & 63)); }
        else { o += (char)(0xF0 | cp >> 18); o += (char)(0x80 | (cp >> 12 & 63)); o += (char)(0x80 | (cp >> 6 & 63)); o += (char)(0x80 | (cp & 63)); }
    }
    return o;
}

bool prompt(const char *title, const std::string &initial, std::string &out, int max_len) {
    static bool loaded;
    if (!loaded) {
        if (sceSysmoduleLoadModule(ORBIS_SYSMODULE_IME_DIALOG) < 0 || sceCommonDialogInitialize() < 0)
            return false;
        loaded = true;
    }
    if (max_len < 1) max_len = 1;
    if (max_len > 512) max_len = 512;

    int32_t user = 0;
    sceUserServiceGetInitialUser(&user);
    std::u16string t = to_utf16(title ? title : ""), init = to_utf16(initial);
    if ((int)init.size() > max_len)
        init.resize(max_len);
    static char16_t buf[512 + 1];
    memset(buf, 0, sizeof buf);
    memcpy(buf, init.c_str(), init.size() * sizeof(char16_t));

    OrbisImeDialogSetting s;
    memset(&s, 0, sizeof s);
    s.userId = user;
    s.type = ORBIS_TYPE_DEFAULT;
    s.supportedLanguages = 0;
    s.enterLabel = ORBIS_BUTTON_LABEL_DEFAULT;
    s.inputMethod = ORBIS__DEFAULT;
    s.maxTextLength = max_len;
    s.inputTextBuffer = (wchar_t *)buf;
    s.horizontalAlignment = ORBIS_H_CENTER;
    s.verticalAlignment = ORBIS_V_CENTER;
    s.title = (const wchar_t *)t.c_str();
    s.posx = 960.0f;
    s.posy = 540.0f;
    if (sceImeDialogInit(&s, nullptr) < 0)
        return false;

    while (sceImeDialogGetStatus() == ORBIS_DIALOG_STATUS_RUNNING) {
        if (g_idle) g_idle();
        else sceKernelUsleep(16000);
    }
    OrbisDialogResult r;
    memset(&r, 0, sizeof r);
    sceImeDialogGetResult(&r);
    sceImeDialogTerm();
    if (r.endstatus != ORBIS_DIALOG_OK)
        return false;
    out = to_utf8(buf);
    return true;
}

} // namespace ime
