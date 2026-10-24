// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"

#include "features/online/ime.h"

#include <orbis/ImeDialog.h>
#include <orbis/UserService.h>

// The system library's wchar_t is 16 bits (UTF-16); the toolchain's is 32, so the buffers are uint16_t, cast at the call.
#define IME_MAX 64

typedef int32_t (*ime_init_fn)(const OrbisImeDialogSetting *, OrbisImeSettingsExtended *);
typedef OrbisDialogStatus (*ime_status_fn)(void);
typedef int32_t (*ime_result_fn)(OrbisDialogResult *);
typedef int32_t (*ime_term_fn)(void);
static ime_init_fn s_init;
static ime_status_fn s_status;
static ime_result_fn s_result;
static ime_term_fn s_term;

static uint16_t s_buf[IME_MAX + 1], s_title[64];
static int s_open;

static int resolve_ime(void) {
    static int tried;
    if (tried)
        return s_init != NULL;
    tried = 1;
    static const char *const names[] = {"libSceImeDialog.sprx", "/system/common/lib/libSceImeDialog.sprx"};
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        int32_t handle = (int32_t)sceKernelLoadStartModule(names[i], 0, NULL, 0, NULL, NULL);
        void *init = NULL, *status = NULL, *result = NULL, *term = NULL;
        if (handle > 0 && sceKernelDlsym(handle, "sceImeDialogInit", &init) == 0 && sceKernelDlsym(handle, "sceImeDialogGetStatus", &status) == 0 &&
            sceKernelDlsym(handle, "sceImeDialogGetResult", &result) == 0 && sceKernelDlsym(handle, "sceImeDialogTerm", &term) == 0) {
            s_init = (ime_init_fn)init, s_status = (ime_status_fn)status, s_result = (ime_result_fn)result, s_term = (ime_term_fn)term;
            rs_log("OrbiSkate: ime: %s handle %d, sceImeDialogInit %p", names[i], handle, init);
            return 1;
        }
        rs_log("OrbiSkate: ime: LoadStartModule('%s') -> 0x%x, symbols not found", names[i], (unsigned)handle);
    }
    return 0;
}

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

int ime_open(const char *title, const char *text, int max_len) {
    if (s_open || !resolve_ime())
        return 0;
    if (s_status() != ORBIS_DIALOG_STATUS_NONE) // a dialog left over (ours or the game's): not ours to close
        return 0;
    int32_t user = -1;
    sceUserServiceGetInitialUser(&user);
    max_len = max_len < 1 ? 1 : max_len > IME_MAX ? IME_MAX : max_len;
    memset(s_buf, 0, sizeof(s_buf));
    to_utf16(text ? text : "", s_buf, (size_t)max_len + 1);
    to_utf16(title ? title : "", s_title, sizeof(s_title) / sizeof(s_title[0]));
    OrbisImeDialogSetting param;
    memset(&param, 0, sizeof(param));
    param.userId = (uint32_t)user;
    param.type = ORBIS_TYPE_DEFAULT;
    param.enterLabel = ORBIS_BUTTON_LABEL_DEFAULT;
    param.maxTextLength = (uint32_t)max_len;
    param.inputTextBuffer = (wchar_t *)s_buf;
    param.posx = 1920 / 2.0f; // the dialog's own 1920 x 1080 space
    param.posy = 1080 / 2.0f;
    param.horizontalAlignment = ORBIS_H_CENTER;
    param.verticalAlignment = ORBIS_V_CENTER;
    param.title = (const wchar_t *)s_title;
    int32_t rc = s_init(&param, NULL);
    rs_log("OrbiSkate: ime: sceImeDialogInit(user 0x%x, %d chars) -> 0x%x", (unsigned)user, max_len, (unsigned)rc);
    s_open = rc == 0;
    return s_open;
}

int ime_poll(char *out, size_t cap) {
    if (!s_open)
        return IME_IDLE;
    OrbisDialogStatus status = s_status();
    if (status == ORBIS_DIALOG_STATUS_RUNNING)
        return IME_RUNNING;
    OrbisDialogResult result;
    memset(&result, 0, sizeof(result));
    int32_t rc = status == ORBIS_DIALOG_STATUS_STOPPED ? s_result(&result) : -1;
    s_term();
    s_open = 0;
    if (rc != 0 || result.endstatus != ORBIS_DIALOG_OK) {
        rs_log("OrbiSkate: ime: closed (status %d, result 0x%x, end %d)", (int)status, (unsigned)rc, (int)result.endstatus);
        return IME_CANCELLED;
    }
    to_utf8(s_buf, out, cap);
    return IME_DONE;
}
