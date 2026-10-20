#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Install GOT hooks (SubmitAndFlip, PadReadState) + optional VideoOut RegisterBuffers.
 * Call once from plugin_load when ENABLE_DEBUG_UI build and config debug_ui=1.
 * eboot_base = main module segment 0 (typically 0x400000). */
void debug_ui_install(uintptr_t eboot_base);

/* Game thread only (client_tick): flush UI file logs; retry VideoOut RegisterBuffers hook. */
void debug_ui_on_tick(void);

/* Status filled by main.c for the overlay window (optional). */
typedef struct RsDebugUiStatus {
    uint64_t elapsed_ms;
    int client_tick_hooked;
    int menu_hook_installed;
    int exec_hook_installed;
    unsigned long menu_calls;
    unsigned long exec_calls;
    uint64_t client_ptr;
} RsDebugUiStatus;

/* Implemented in main.c under ENABLE_DEBUG_UI. */
void rs_debug_ui_fill_status(RsDebugUiStatus *out);

#ifdef __cplusplus
}
#endif
