// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"

#include "features/online/ime.h"

#include <orbis/ImeDialog.h>
#include <orbis/Sysmodule.h>

// The system library's wchar_t is 16 bits (UTF-16); the toolchain's is 32, so the buffers are uint16_t, cast at the call.
#define IME_MAX 64

static uint16_t s_buf[IME_MAX + 1], s_title[64];
static int s_open;

// UTF-8 in, UTF-16 out (code points past the BMP become '?').
static void to_utf16(const char *in, uint16_t *out, size_t cap) {
    size_t n = 0;
    const unsigned char *p = (const unsigned char *)in;
    while (*p && n + 1 < cap) {
        uint32_t c = *p++;
        int more = c >= 0xf0 ? 3 : c >= 0xe0 ? 2 : c >= 0xc0 ? 1 : 0;
        c &= more == 3 ? 0x07 : more == 2 ? 0x0f : more == 1 ? 0x1f : 0x7f;
        for (; more && (*p & 0xc0) == 0x80; more--)
            c = (c << 6) | (*p++ & 0x3f);
        out[n++] = c > 0xffff ? '?' : (uint16_t)c;
    }
    out[n] = 0;
}

// UTF-16 in, UTF-8 out, without the characters the plugin's JSON cannot carry unescaped.
static void to_utf8(const uint16_t *in, char *out, size_t cap) {
    size_t n = 0;
    for (; *in && cap; in++) {
        uint32_t c = *in;
        if (c < 0x20 || c == '"' || c == '\\' || (c >= 0xd800 && c < 0xe000))
            continue;
        size_t len = c < 0x80 ? 1 : c < 0x800 ? 2 : 3;
        if (n + len >= cap)
            break;
        if (len == 1)
            out[n++] = (char)c;
        else if (len == 2)
            out[n++] = (char)(0xc0 | c >> 6), out[n++] = (char)(0x80 | (c & 0x3f));
        else
            out[n++] = (char)(0xe0 | c >> 12), out[n++] = (char)(0x80 | ((c >> 6) & 0x3f)), out[n++] = (char)(0x80 | (c & 0x3f));
    }
    if (cap)
        out[n] = 0;
}

// As PS4-Store (git.lbxmb.fr/lbxmb/PS4-Store, Store/source/utils.cpp Keyboard): the system module loaded first, user 0xFE,
// basic latin, the dialog's default place. The run of 2026-10-24 crashed inside sceImeDialogInit with the initial user, the
// default type and a centred position, without the module load.
int ime_open(const char *title, const char *text, int max_len) {
    if (s_open)
        return 0;
    int32_t rc = sceSysmoduleLoadModule(ORBIS_SYSMODULE_IME_DIALOG);
    OrbisDialogStatus status = sceImeDialogGetStatus();
    rs_log("OrbiSkate: ime: sceSysmoduleLoadModule(IME_DIALOG) -> 0x%x, status %d", (unsigned)rc, (int)status);
    if (status != ORBIS_DIALOG_STATUS_NONE) // a dialog left over (ours or the game's): not ours to close
        return 0;
    max_len = max_len < 1 ? 1 : max_len > IME_MAX ? IME_MAX : max_len;
    memset(s_buf, 0, sizeof(s_buf));
    to_utf16(text ? text : "", s_buf, (size_t)max_len + 1);
    to_utf16(title ? title : "", s_title, sizeof(s_title) / sizeof(s_title[0]));
    OrbisImeDialogSetting param;
    memset(&param, 0, sizeof(param));
    param.userId = 0xfe;
    param.type = ORBIS_TYPE_BASIC_LATIN;
    param.enterLabel = ORBIS_BUTTON_LABEL_DEFAULT;
    param.maxTextLength = (uint32_t)max_len;
    param.inputTextBuffer = (wchar_t *)s_buf;
    param.title = (const wchar_t *)s_title;
    rs_log("OrbiSkate: ime: sceImeDialogInit(%d chars)...", max_len);
    rc = sceImeDialogInit(&param, NULL);
    rs_log("OrbiSkate: ime: sceImeDialogInit -> 0x%x", (unsigned)rc);
    s_open = rc == 0;
    return s_open;
}

int ime_poll(char *out, size_t cap) {
    if (!s_open)
        return IME_IDLE;
    OrbisDialogStatus status = sceImeDialogGetStatus();
    if (status == ORBIS_DIALOG_STATUS_RUNNING)
        return IME_RUNNING;
    OrbisDialogResult result;
    memset(&result, 0, sizeof(result));
    int32_t rc = status == ORBIS_DIALOG_STATUS_STOPPED ? sceImeDialogGetResult(&result) : -1;
    sceImeDialogTerm();
    s_open = 0;
    if (rc != 0 || result.endstatus != ORBIS_DIALOG_OK) {
        rs_log("OrbiSkate: ime: closed (status %d, result 0x%x, end %d)", (int)status, (unsigned)rc, (int)result.endstatus);
        return IME_CANCELLED;
    }
    to_utf8(s_buf, out, cap);
    return IME_DONE;
}
