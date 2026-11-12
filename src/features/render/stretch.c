// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"
#include "features/render/stretch.h"

// Stretched resolution (stretch_aspect in menu.ini): the 3D views get a narrower aspect than the 16:9 output, so the picture
// is stretched sideways. The game copies the viewport's aspect into view+0x158 at two places only, the view constructor and
// the display settings refresh (notes/re/render_stretch.md). Each `vmovsd; vshufps; vmovlps [view+0x158]` run is replaced by
// `jmp [rip+0]; stub`: the stub runs the same three instructions, puts our aspect in the low lane when it is set, and jumps back.
// Both sites are followed by instructions that set the flags before reading them, so the stub's cmp is harmless.

__attribute__((visibility("hidden"))) volatile float rs_stretch_aspect; // 0: the game's own
__attribute__((visibility("hidden"))) uint64_t rs_stretch_resume_refresh, rs_stretch_resume_ctor;
// The views' owner (rbx in rs_view_aspect_refresh, view+0x488 in the ctor) and how often each stub ran.
__attribute__((visibility("hidden"))) volatile uint64_t rs_stretch_manager;
__attribute__((visibility("hidden"))) volatile uint32_t rs_stretch_hits_refresh, rs_stretch_hits_ctor;

__attribute__((naked)) static void refresh_stub(void) {
    __asm__ volatile("movq %rbx, rs_stretch_manager(%rip)\n" // rbx = the owner (a1) for the whole function
                     "incl rs_stretch_hits_refresh(%rip)\n"
                     ".byte 0xc5,0xfb,0x10,0x45,0xbc\n"      // vmovsd xmm0, [rbp-0x44]
                     ".byte 0xc5,0xf8,0xc6,0xc0,0xe1\n"      // vshufps xmm0, xmm0, xmm0, 0xe1
                     "cmpl $0, rs_stretch_aspect(%rip)\n"
                     "je 1f\n"
                     "vinsertps $0x00, rs_stretch_aspect(%rip), %xmm0, %xmm0\n"
                     "1: vmovlps %xmm0, 0x158(%r14)\n"
                     "jmp *rs_stretch_resume_refresh(%rip)\n");
}

__attribute__((naked)) static void ctor_stub(void) {
    __asm__ volatile("pushq %rax\n" // the ctor calls functions: no red zone under rsp
                     "movq 0x488(%rbx), %rax\n" // view->owner, stored at IDA 0x5f6a828 before this site
                     "movq %rax, rs_stretch_manager(%rip)\n"
                     "popq %rax\n"
                     "incl rs_stretch_hits_ctor(%rip)\n"
                     ".byte 0xc5,0xfb,0x10,0x85,0x54,0xff,0xff,0xff\n" // vmovsd xmm0, [rbp-0xac]
                     ".byte 0xc5,0xf8,0xc6,0xc0,0xe1\n"                // vshufps xmm0, xmm0, xmm0, 0xe1
                     "cmpl $0, rs_stretch_aspect(%rip)\n"
                     "je 1f\n"
                     "vinsertps $0x00, rs_stretch_aspect(%rip), %xmm0, %xmm0\n"
                     "1: vmovlps %xmm0, 0x158(%rbx)\n"
                     "jmp *rs_stretch_resume_ctor(%rip)\n");
}

static int g_hooked;

static const float k_aspects[RS_STRETCH_MODES] = {0.0f, 4.0f / 3.0f, 5.0f / 4.0f, 16.0f / 10.0f};

void rs_stretch_set(int mode) {
    if (mode < 0 || mode >= RS_STRETCH_MODES)
        mode = 0;
    rs_stretch_aspect = k_aspects[mode];
    cfg_value_set("stretch_aspect", (float)mode);
    // A map change keeps the views (console test of 2026-11-12: no change): set the owner's force byte (+0x60, read and
    // cleared at the top of rs_view_aspect_refresh), so its next call rewrites every view's aspect.
    uintptr_t m = (uintptr_t)rs_stretch_manager;
    int forced = m && readable(m + 0x60, 1, NULL, NULL);
    if (forced)
        *(volatile uint8_t *)(m + 0x60) = 1;
    rs_log("OrbiSkate: stretch: mode %d (aspect %.3f), owner %p %s, stub runs: refresh %u ctor %u", mode, (double)rs_stretch_aspect, (void *)m,
           forced ? "refresh forced" : "not known", rs_stretch_hits_refresh, rs_stretch_hits_ctor);
}

int rs_stretch_mode(void) {
    int mode = (int)cfg_value("stretch_aspect", 0);
    return mode < 0 || mode >= RS_STRETCH_MODES ? 0 : mode;
}

int rs_stretch_hooked(void) { return g_hooked; }

static int hook_site(const char *site_name, void (*stub)(void), uint64_t *resume) {
    const AddrSite *site = find_site(site_name);
    uint64_t at = checked_site(site, site_name);
    if (!at)
        return 0;
    uint8_t patch[32];
    memset(patch, 0x90, site->length);
    patch[0] = 0xff, patch[1] = 0x25; // jmp [rip+0] then the 8-byte stub address
    memset(patch + 2, 0, 4);
    uint64_t to = (uint64_t)(void *)stub;
    memcpy(patch + 6, &to, 8);
    *resume = at + site->length;
    apply_patch(site_name, "stretch_hooks", at, site->bytes, site->length, at, patch, site->length);
    return memcmp((const void *)at, patch, site->length) == 0;
}

void hook_stretch(void) {
    rs_stretch_aspect = k_aspects[rs_stretch_mode()];
    int ok = hook_site("view_aspect_ctor", ctor_stub, &rs_stretch_resume_ctor);
    ok += hook_site("view_aspect_refresh", refresh_stub, &rs_stretch_resume_refresh);
    g_hooked = ok == 2;
    rs_log("OrbiSkate: stretch: %d of 2 aspect sites hooked, aspect %.3f", ok, (double)rs_stretch_aspect);
}
