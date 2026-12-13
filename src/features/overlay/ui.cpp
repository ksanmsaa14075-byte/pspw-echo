// SPDX-License-Identifier: GPL-3.0-or-later
//
// Dear ImGui (third_party/imgui_orbis) with a CPU triangle rasterizer as renderer backend. The image is opaque: the window is drawn over a
// solid background, so the overlay thread only writes into the display buffer and never reads it (reads of video memory are slow).

#include "features/overlay/ui.h"
extern "C" {
#include "core/config.h"
}

#include "features/debug_ui/controller.h"
#include "features/debug_ui/menu.h"
#include "features/debug_ui/skate_theme.h" // Ex's skate. colours, header-only
#include "features/plugins/plugins.h"         // RsShape
#include "modmerge/modmerge.h"                 // modmerge_ui_image
#include "imgui.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define STBI_NO_STDIO
#define STBI_NO_HDR
#define STBI_NO_LINEAR
#define STBI_NO_THREAD_LOCALS // no TLS in a plugin module
#define STBI_ASSERT(x) ((void)0) // the console's libc has no __assert_fail
#define STBI_ONLY_PNG
#define STB_IMAGE_IMPLEMENTATION
#include <stb/stb_image.h>

#include <stdio.h>

static uint32_t g_stage[RS_UI_W * RS_UI_H];
static uint32_t g_labels[RS_UI_W * RS_LABEL_ROWS * RS_LABEL_H_MAX]; // nametag labels, one row of rs_ui_labels' *row_h pixels each
static uint32_t g_page[RS_PAGE_W * RS_PAGE_H];                   // pause-menu page, transparent where nothing is drawn
static uint32_t g_chat[RS_CHAT_W * RS_CHAT_ROWS * RS_CHAT_H_MAX];  // chat panel, one row of rs_ui_chat's *row_h pixels each
static uint32_t g_toast[RS_CHAT_W * RS_CHAT_H_MAX];                // merge toast, one row
static uint32_t *g_dst = g_stage; // what the rasterizer draws into, g_dst_w wide and g_dst_h high
static int g_dst_w = RS_UI_W, g_dst_h = RS_UI_H;
static bool g_ready;
static uint32_t g_serial;
// A sheet is copied onto the game's frame without blending (overlay.c write_sheet): a game picture's texel on nothing drawn yet
// is kept whole from half alpha up and left out below, not darkened against the sheet's black (draw_image's textures).
static bool g_cut;
static char g_cut_tag;

static inline int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

static inline void blend(uint32_t *dst, uint32_t r, uint32_t g, uint32_t b, uint32_t a) {
    uint32_t d = *dst;
    if (g_cut && !(d >> 24)) {
        if (a < 128)
            return;
        a = 255;
    }
    uint32_t ia = 255 - a;
    uint32_t dr = d & 0xff, dg = (d >> 8) & 0xff, db = (d >> 16) & 0xff;
    *dst = 0xff000000u | (((b * a + db * ia) / 255) << 16) | (((g * a + dg * ia) / 255) << 8) | ((r * a + dr * ia) / 255);
}

// ceil() without libm.
static inline int ceil_i(float v) {
    int i = (int)v;
    return (float)i < v ? i + 1 : i;
}

static void raster_triangle(const ImDrawVert &v0, const ImDrawVert &v1, const ImDrawVert &v2, const ImTextureData *tex, int cx0, int cy0, int cx1,
                            int cy1) {
    float area = (v1.pos.x - v0.pos.x) * (v2.pos.y - v0.pos.y) - (v1.pos.y - v0.pos.y) * (v2.pos.x - v0.pos.x);
    if (area == 0.f)
        return;
    const ImDrawVert *a = &v0, *b = &v1, *c = &v2;
    if (area < 0.f) {
        const ImDrawVert *t = b;
        b = c, c = t, area = -area;
    }
    const ImVec2 &pa = a->pos, &pb = b->pos, &pc = c->pos;
    float miny = pa.y < pb.y ? pa.y : pb.y, maxy = pa.y > pb.y ? pa.y : pb.y;
    miny = miny < pc.y ? miny : pc.y, maxy = maxy > pc.y ? maxy : pc.y;
    // Pixels whose centre is inside, rows and columns half-open: two triangles sharing an edge never both draw (or both skip) a pixel.
    int y0 = clampi(ceil_i(miny - 0.5f), cy0, cy1), y1 = clampi(ceil_i(maxy - 0.5f), cy0, cy1);
    float inv = 1.f / area;
    uint32_t ca = a->col, cb = b->col, cc = c->col;
    // Flat colour and one texel (every filled rectangle, the white pixel of the atlas): the span is a constant.
    bool flat = ca == cb && cb == cc && (!tex || !tex->Pixels || (a->uv.x == b->uv.x && a->uv.x == c->uv.x && a->uv.y == b->uv.y && a->uv.y == c->uv.y));
    uint32_t fr = 0, fg = 0, fb = 0, fa = 0;
    if (flat) {
        float al = (float)(ca >> 24);
        float r = (float)(ca & 0xff), g = (float)((ca >> 8) & 0xff), bl = (float)((ca >> 16) & 0xff);
        if (tex && tex->Pixels) {
            int tx = clampi((int)(a->uv.x * (float)tex->Width), 0, tex->Width - 1), ty = clampi((int)(a->uv.y * (float)tex->Height), 0, tex->Height - 1);
            const unsigned char *p = tex->Pixels + ((size_t)ty * (size_t)tex->Width + (size_t)tx) * (size_t)tex->BytesPerPixel;
            if (tex->Format == ImTextureFormat_Alpha8)
                al = al * (float)p[0] / 255.f;
            else
                r = r * (float)p[0] / 255.f, g = g * (float)p[1] / 255.f, bl = bl * (float)p[2] / 255.f, al = al * (float)p[3] / 255.f;
        }
        fr = (uint32_t)clampi((int)r, 0, 255), fg = (uint32_t)clampi((int)g, 0, 255), fb = (uint32_t)clampi((int)bl, 0, 255);
        fa = (uint32_t)clampi((int)(al + 0.5f), 0, 255);
        if (!fa)
            return;
    }
    const ImVec2 *pts[3] = {&pa, &pb, &pc};
    for (int y = y0; y < y1; y++) {
        float py = (float)y + 0.5f, xl = 1e30f, xr = -1e30f;
        for (int e = 0; e < 3; e++) {
            const ImVec2 &p = *pts[e], &q = *pts[(e + 1) % 3];
            if ((p.y <= py) == (q.y <= py))
                continue;
            float x = p.x + (py - p.y) * (q.x - p.x) / (q.y - p.y);
            xl = x < xl ? x : xl, xr = x > xr ? x : xr;
        }
        if (xl > xr)
            continue;
        int x0 = clampi(ceil_i(xl - 0.5f), cx0, cx1), x1 = clampi(ceil_i(xr - 0.5f), cx0, cx1);
        uint32_t *row = &g_dst[y * g_dst_w];
        if (flat) {
            if (fa == 255) {
                uint32_t px = 0xff000000u | (fb << 16) | (fg << 8) | fr;
                for (int x = x0; x < x1; x++)
                    row[x] = px;
            } else {
                for (int x = x0; x < x1; x++)
                    blend(&row[x], fr, fg, fb, fa);
            }
            continue;
        }
        for (int x = x0; x < x1; x++) {
            float px = (float)x + 0.5f;
            float w0 = ((pc.x - pb.x) * (py - pb.y) - (pc.y - pb.y) * (px - pb.x)) * inv;
            float w1 = ((pa.x - pc.x) * (py - pc.y) - (pa.y - pc.y) * (px - pc.x)) * inv;
            float w2 = 1.f - w0 - w1;
            float r = w0 * (float)(ca & 0xff) + w1 * (float)(cb & 0xff) + w2 * (float)(cc & 0xff);
            float g = w0 * (float)((ca >> 8) & 0xff) + w1 * (float)((cb >> 8) & 0xff) + w2 * (float)((cc >> 8) & 0xff);
            float bl = w0 * (float)((ca >> 16) & 0xff) + w1 * (float)((cb >> 16) & 0xff) + w2 * (float)((cc >> 16) & 0xff);
            float al = w0 * (float)(ca >> 24) + w1 * (float)(cb >> 24) + w2 * (float)(cc >> 24);
            if (tex && tex->Pixels) {
                float u = w0 * a->uv.x + w1 * b->uv.x + w2 * c->uv.x, v = w0 * a->uv.y + w1 * b->uv.y + w2 * c->uv.y;
                int tx = clampi((int)(u * (float)tex->Width), 0, tex->Width - 1), ty = clampi((int)(v * (float)tex->Height), 0, tex->Height - 1);
                const unsigned char *p = tex->Pixels + ((size_t)ty * (size_t)tex->Width + (size_t)tx) * (size_t)tex->BytesPerPixel;
                if (tex->Format == ImTextureFormat_Alpha8) {
                    al = al * (float)p[0] / 255.f;
                } else {
                    r = r * (float)p[0] / 255.f, g = g * (float)p[1] / 255.f, bl = bl * (float)p[2] / 255.f, al = al * (float)p[3] / 255.f;
                }
            }
            uint32_t ia = (uint32_t)clampi((int)(al + 0.5f), 0, 255);
            if (ia)
                blend(&row[x], (uint32_t)clampi((int)r, 0, 255), (uint32_t)clampi((int)g, 0, 255), (uint32_t)clampi((int)bl, 0, 255), ia);
        }
    }
}

// Texture requests of ImGui 1.92: the pixels live on the CPU already, the id is the ImTextureData itself.
static void update_textures(ImDrawData *dd) {
    if (!dd->Textures)
        return;
    for (ImTextureData *tex : *dd->Textures) {
        if (tex->Status == ImTextureStatus_WantCreate || tex->Status == ImTextureStatus_WantUpdates) {
            tex->SetTexID((ImTextureID)(uintptr_t)tex);
            tex->SetStatus(ImTextureStatus_OK);
        } else if (tex->Status == ImTextureStatus_WantDestroy && tex->UnusedFrames > 0) {
            tex->SetTexID(ImTextureID_Invalid);
            tex->SetStatus(ImTextureStatus_Destroyed);
        }
    }
}

static void render(ImDrawData *dd) {
    update_textures(dd);
    for (int n = 0; n < dd->CmdListsCount; n++) {
        const ImDrawList *list = dd->CmdLists[n];
        const ImDrawVert *vtx = list->VtxBuffer.Data;
        const ImDrawIdx *idx = list->IdxBuffer.Data;
        for (int i = 0; i < list->CmdBuffer.Size; i++) {
            const ImDrawCmd *cmd = &list->CmdBuffer[i];
            if (cmd->UserCallback)
                continue;
            int cx0 = clampi((int)cmd->ClipRect.x, 0, g_dst_w), cy0 = clampi((int)cmd->ClipRect.y, 0, g_dst_h);
            int cx1 = clampi((int)cmd->ClipRect.z, 0, g_dst_w), cy1 = clampi((int)cmd->ClipRect.w, 0, g_dst_h);
            if (cx1 <= cx0 || cy1 <= cy0)
                continue;
            const ImTextureData *tex = (const ImTextureData *)(uintptr_t)cmd->GetTexID();
            g_cut = tex && tex->BackendUserData == &g_cut_tag;
            for (unsigned t = 0; t + 2 < cmd->ElemCount; t += 3) {
                const ImDrawIdx *ix = idx + cmd->IdxOffset + t;
                raster_triangle(vtx[cmd->VtxOffset + ix[0]], vtx[cmd->VtxOffset + ix[1]], vtx[cmd->VtxOffset + ix[2]], tex, cx0, cy0, cx1, cy1);
            }
        }
    }
    g_cut = false;
}

// C side (overlay/pad.c).
extern "C" {
void overlay_pad_state(uint32_t *buttons, int *lx, int *ly);
void overlay_pad_right(int *rx, int *ry);
int game_map_picture(int index, uint32_t *out); // features/assets/game_textures.c
int game_custom_pictures_done(void);
extern "C" int travel_destination_count(void);
extern "C" int travel_custom_first(void);
extern "C" const char *travel_destination_id(int index);
extern "C" const char *travel_destination_name(int index);
extern "C" const char *travel_destination_mod(int index);
extern "C" int travel_queue_destination(int index);
void overlay_menu_close(void);
void overlay_pad_press_back(void);
const uint32_t *overlay_page_scene(void); // overlay.c
int overlay_page_backdrop(void);
uint64_t sceKernelGetProcessTime(void);
}

// Orbis pad buttons (orbis/_types/pad.h) to ImGui gamepad keys.
static void feed_pad(ImGuiIO &io, uint32_t buttons, int lx, int ly) {
    static const struct {
        uint32_t bit;
        ImGuiKey key;
    } k_map[] = {{0x10, ImGuiKey_GamepadDpadUp},   {0x20, ImGuiKey_GamepadDpadRight}, {0x40, ImGuiKey_GamepadDpadDown},
                 {0x80, ImGuiKey_GamepadDpadLeft}, {0x4000, ImGuiKey_GamepadFaceDown}, {0x2000, ImGuiKey_GamepadFaceRight},
                 {0x8000, ImGuiKey_GamepadFaceLeft}, {0x1000, ImGuiKey_GamepadFaceUp}, {0x400, ImGuiKey_GamepadL1},
                 {0x800, ImGuiKey_GamepadR1},       {0x100, ImGuiKey_GamepadL2},       {0x200, ImGuiKey_GamepadR2}};
    for (const auto &m : k_map)
        io.AddKeyEvent(m.key, (buttons & m.bit) != 0);
    auto axis = [](int v) { return v > 250 ? (float)(v - 250) / 750.f : 0.f; };
    // down only past the dead zone: a stick resting a few units off centre sent "down" with a zero value, and the menu (IsKeyPressed) moved
    // or stepped a slider by itself (testers, 2026-10-27)
    auto stick = [&](ImGuiKey key, int v) { io.AddKeyAnalogEvent(key, axis(v) > 0.f, axis(v)); };
    stick(ImGuiKey_GamepadLStickLeft, -lx);
    stick(ImGuiKey_GamepadLStickRight, lx);
    stick(ImGuiKey_GamepadLStickUp, -ly);
    stick(ImGuiKey_GamepadLStickDown, ly);
}

extern "C" uint32_t rs_ui_serial(void) { return g_serial; }

static void ensure_ready(void) {
    if (g_ready)
        return;
    ImGui::CreateContext();
    ImGuiIO &io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures | ImGuiBackendFlags_HasGamepad;
    orbiskate::skate_theme::apply_style();
    ImGui::GetStyle().WindowPadding = ImVec2(18.f, 14.f);
    ImGui::GetStyle().FontSizeBase = 16.f;
    debug_ui_menu_load_fonts();
    g_ready = true;
}

// A frame of its own with no window, only the foreground list: label i in row i on a clear (alpha 0) background, so a drawn pixel is
// any with a non-zero alpha. "name\tdistance": the name in the menu's bold font and the distance in grey, on an opaque rounded dark
// pill (ReSkate's bubble colours, theme::ink): the overlay writes pixels without reading the screen, so nothing can be translucent.
// Same thread as rs_ui_frame (the overlay's ui thread).
extern "C" float rs_ui_text_scale(void) {
    const int i = (int)cfg_value("overlay_text_size", 0);
    return i == 2 ? 1.5f : i == 1 ? 1.25f : 1.f;
}

extern "C" const uint32_t *rs_ui_labels(const char *const *text, int n, int *width, int *row_h) {
    ensure_ready();
    const float s = rs_ui_text_scale();
    const int LH = (int)(RS_LABEL_H * s);
    *row_h = LH;
    ImGuiIO &io = ImGui::GetIO();
    io.DisplaySize = ImVec2((float)RS_UI_W, (float)(RS_LABEL_ROWS * LH));
    io.DeltaTime = 1.f / 60.f;
    ImGui::NewFrame();
    ImDrawList *dl = ImGui::GetForegroundDrawList();
    ImFont *bold = debug_ui_menu_font_bold() ? debug_ui_menu_font_bold() : ImGui::GetFont();
    ImFont *body = debug_ui_menu_font_body() ? debug_ui_menu_font_body() : ImGui::GetFont();
    const float name_px = RS_LABEL_FONT * s, detail_px = name_px * 0.72f, pad = 12.f * s, gap = 9.f * s, top = 2.f * s, h = LH - 4.f * s;
    for (int i = 0; i < n && i < RS_LABEL_ROWS; i++) {
        width[i] = 0;
        if (!text[i] || !text[i][0])
            continue;
        // "ROLE\x1fname\tdistance": the role is a coloured badge before the name (ReSkate role_badge.h colours).
        // Without a role, role and role_end are the same empty string: role_end = text[i] made rl the distance between two unrelated
        // strings, a badge the width of the sheet (speed HUD, console 2026-10-31; nametags always carry the separator).
        const char *us = strchr(text[i], '\x1f'), *role = us ? text[i] : "", *role_end = us ? us : role;
        const char *nm = us ? us + 1 : text[i];
        const char *tab = strchr(nm, '\t'), *name_end = tab ? tab : nm + strlen(nm);
        const char *detail = tab ? tab + 1 : "";
        // A creator's custom colour rides after the role as "\x1eRRGGBB" (nametags.c): the badge text stops at it.
        const char *rc = (const char *)memchr(role, '\x1e', (size_t)(role_end - role));
        const size_t rl = (size_t)((rc ? rc : role_end) - role);
        ImU32 rcol = rl == 4 && !strncmp(role, "HOST", 4)    ? IM_COL32(0x5e, 0xc8, 0xff, 255)  // host: blue
                     : rl == 15 && !strncmp(role, "CONTENT", 7) ? IM_COL32(0xff, 0xc8, 0x3c, 255) // content creator: gold
                     : rl == 6 && !strncmp(role, "FRIEND", 6) ? IM_COL32(0x7b, 0xe0, 0x8a, 255)  // friend: green (ReSkate nametag_friend)
                                                                 : IM_COL32(190, 192, 198, 255);   // player: grey
        if (rc && role_end - rc == 7) {
            const unsigned long v = strtoul(rc + 1, nullptr, 16);
            rcol = IM_COL32((v >> 16) & 255, (v >> 8) & 255, v & 255, 255);
        }
        role_end = rc ? rc : role_end;
        const float role_px = name_px * 0.6f;
        ImVec2 rsz = rl ? bold->CalcTextSizeA(role_px, FLT_MAX, 0.f, role, role_end) : ImVec2(0.f, 0.f);
        const float badge_w = rl ? rsz.x + 12.f * s : 0.f;
        ImVec2 name = bold->CalcTextSizeA(name_px, FLT_MAX, 0.f, nm, name_end);
        ImVec2 dist = detail[0] ? body->CalcTextSizeA(detail_px, FLT_MAX, 0.f, detail) : ImVec2(0.f, 0.f);
        float w = pad * 2.f + (rl ? badge_w + gap : 0.f) + name.x + (detail[0] ? gap + dist.x : 0.f);
        w = w > (float)RS_UI_W ? (float)RS_UI_W : w;
        float y = (float)(i * LH) + top;
        dl->AddRectFilled(ImVec2(0.f, y), ImVec2(w, y + h), IM_COL32(26, 26, 26, 255), h * 0.5f);
        float nx = pad;
        if (rl) {
            const float bh = rsz.y + 4.f * s, by = y + (h - bh) * 0.5f;
            dl->AddRectFilled(ImVec2(pad - 4.f * s, by), ImVec2(pad - 4.f * s + badge_w, by + bh), rcol, bh * 0.3f);
            dl->AddText(bold, role_px, ImVec2(pad + 2.f * s, by + 2.f * s), IM_COL32(18, 18, 22, 255), role, role_end);
            nx = pad - 4.f * s + badge_w + gap;
        }
        dl->AddText(bold, name_px, ImVec2(nx, y + (h - name.y) * 0.5f), IM_COL32(245, 245, 245, 255), nm, name_end);
        if (detail[0])
            dl->AddText(body, detail_px, ImVec2(nx + name.x + gap, y + (h - dist.y) * 0.5f), IM_COL32(150, 152, 158, 255), detail);
        width[i] = clampi((int)w + 1, 0, RS_UI_W);
    }
    ImGui::Render();
    memset(g_labels, 0, sizeof(g_labels));
    g_dst = g_labels, g_dst_w = RS_UI_W, g_dst_h = RS_LABEL_ROWS * LH;
    render(ImGui::GetDrawData());
    g_dst = g_stage, g_dst_w = RS_UI_W, g_dst_h = RS_UI_H;
    return g_labels;
}

// A line dimming towards its own pill as it ages: the overlay writes pixels without reading the screen, so ReSkate's translucent fade
// cannot be reproduced, the two colours are mixed here instead.
static ImU32 dim(ImU32 colour, uint8_t alpha) {
    const uint32_t pill = 26, a = alpha;
    const uint32_t r = (pill * (255 - a) + (colour & 0xff) * a) / 255;
    const uint32_t g = (pill * (255 - a) + ((colour >> 8) & 0xff) * a) / 255;
    const uint32_t b = (pill * (255 - a) + ((colour >> 16) & 0xff) * a) / 255;
    return IM_COL32(r, g, b, 255);
}

// A frame of its own with no window, only the foreground list: row i on an opaque rounded pill at the left of an RS_CHAT_W x
// (RS_CHAT_ROWS * RS_CHAT_H) image, transparent elsewhere.
// "name\tmessage": the name in the sender's colour and the message after it, in white; a line of the session's own has no tab and is
// drawn in its own colour. Same thread as rs_ui_frame (the overlay's ui thread).
extern "C" const uint32_t *rs_ui_chat(const char *const *text, const uint32_t *colours, const uint8_t *alpha, int n, int *width, int *row_h) {
    ensure_ready();
    const float s = rs_ui_text_scale();
    const int CH = (int)(RS_CHAT_H * s);
    *row_h = CH;
    ImGuiIO &io = ImGui::GetIO();
    io.DisplaySize = ImVec2((float)RS_CHAT_W, (float)(RS_CHAT_ROWS * CH));
    io.DeltaTime = 1.f / 60.f;
    ImGui::NewFrame();
    ImDrawList *dl = ImGui::GetForegroundDrawList();
    ImFont *bold = debug_ui_menu_font_bold() ? debug_ui_menu_font_bold() : ImGui::GetFont();
    ImFont *body = debug_ui_menu_font_body() ? debug_ui_menu_font_body() : ImGui::GetFont();
    const float px = RS_CHAT_FONT * s, pad = 10.f * s, gap = 5.f * s, top = 3.f * s, h = CH - 6.f * s;
    const uint32_t paper = 0xfff5f5f5u;
    for (int i = 0; i < n && i < RS_CHAT_ROWS; i++) {
        width[i] = 0;
        if (!text[i] || !text[i][0])
            continue;
        const char *tab = strchr(text[i], '\t'), *name_end = tab ? tab : text[i] + strlen(text[i]);
        const char *said = tab ? tab + 1 : text[i];
        ImVec2 name = tab ? bold->CalcTextSizeA(px, FLT_MAX, 0.f, text[i], name_end) : ImVec2(0.f, 0.f);
        ImVec2 more = body->CalcTextSizeA(px, FLT_MAX, 0.f, said);
        const uint32_t fade = alpha ? alpha[i] : 255;
        float w = pad * 2.f + name.x + (tab ? gap : 0.f) + more.x;
        w = w > (float)RS_CHAT_W ? (float)RS_CHAT_W : w;
        const float y = (float)(i * CH) + top;
        dl->AddRectFilled(ImVec2(0.f, y), ImVec2(w, y + h), IM_COL32(26, 26, 26, 255), 5.f * s);
        float x = pad;
        if (tab) {
            dl->AddText(bold, px, ImVec2(x, y + (h - name.y) * 0.5f), dim(colours ? colours[i] : paper, (uint8_t)fade), text[i], name_end);
            x += name.x + gap;
        }
        dl->AddText(body, px, ImVec2(x, y + (h - more.y) * 0.5f), dim(tab ? paper : (colours ? colours[i] : paper), (uint8_t)fade), said);
        width[i] = clampi((int)w + 1, 0, RS_CHAT_W);
    }
    ImGui::Render();
    memset(g_chat, 0, sizeof(g_chat));
    g_dst = g_chat, g_dst_w = RS_CHAT_W, g_dst_h = RS_CHAT_ROWS * CH;
    render(ImGui::GetDrawData());
    g_dst = g_stage, g_dst_w = RS_UI_W, g_dst_h = RS_UI_H;
    return g_chat;
}

// One row like a chat line, on the menu's blue instead of the dark pill.
extern "C" const uint32_t *rs_ui_toast(const char *text, int *w, int *h) {
    ensure_ready();
    const float s = rs_ui_text_scale();
    const int CH = (int)(RS_CHAT_H * s);
    *h = CH;
    ImGuiIO &io = ImGui::GetIO();
    io.DisplaySize = ImVec2((float)RS_CHAT_W, (float)CH);
    io.DeltaTime = 1.f / 60.f;
    ImGui::NewFrame();
    ImDrawList *dl = ImGui::GetForegroundDrawList();
    ImFont *bold = debug_ui_menu_font_bold() ? debug_ui_menu_font_bold() : ImGui::GetFont();
    const float px = RS_CHAT_FONT * s, pad = 12.f * s, top = 3.f * s, bh = CH - 6.f * s;
    const ImVec2 size = bold->CalcTextSizeA(px, FLT_MAX, 0.f, text);
    float width = pad * 2.f + size.x;
    width = width > (float)RS_CHAT_W ? (float)RS_CHAT_W : width;
    dl->AddRectFilled(ImVec2(0.f, top), ImVec2(width, top + bh), orbiskate::skate_theme::blue);
    dl->AddText(bold, px, ImVec2(pad, top + (bh - size.y) * 0.5f), orbiskate::skate_theme::white, text);
    *w = clampi((int)width + 1, 0, RS_CHAT_W);
    ImGui::Render();
    memset(g_toast, 0, sizeof(g_toast));
    g_dst = g_toast, g_dst_w = RS_CHAT_W, g_dst_h = CH;
    render(ImGui::GetDrawData());
    g_dst = g_stage, g_dst_w = RS_UI_W, g_dst_h = RS_UI_H;
    return g_toast;
}

// A game_image shape, as ReSkate's game_images.cpp draws it: picture e.image (alpha, its own ImTextureData made once and
// kept) tinted by e.colour into the box a-b.
static void draw_image(ImDrawList *dl, const RsShape &e, ImVec2 min, ImVec2 max) {
    static ImTextureData *tex[32];
    int w = 0, h = 0;
    const unsigned char *alpha = e.image >= 0 && e.image < 32 ? modmerge_ui_image(e.image, &w, &h) : nullptr;
    if (!alpha || w <= 0 || h <= 0 || max.x <= min.x || max.y <= min.y)
        return;
    if (!tex[e.image]) {
        ImTextureData *t = IM_NEW(ImTextureData)();
        t->Format = ImTextureFormat_Alpha8, t->Width = w, t->Height = h, t->BytesPerPixel = 1;
        t->Pixels = const_cast<unsigned char *>(alpha);
        t->SetTexID((ImTextureID)(uintptr_t)t), t->SetStatus(ImTextureStatus_OK);
        t->BackendUserData = &g_cut_tag;
        tex[e.image] = t;
    }
    const ImTextureRef ref((ImTextureID)(uintptr_t)tex[e.image]);
    if (e.fit == 1) { // its body stretched on the box, the rest around it
        const float bw = (max.x - min.x) / (e.body[2] - e.body[0]), bh = (max.y - min.y) / (e.body[3] - e.body[1]);
        const ImVec2 at(min.x - e.body[0] * bw, min.y - e.body[1] * bh);
        dl->AddImage(ref, at, ImVec2(at.x + bw, at.y + bh), ImVec2(0.f, 0.f), ImVec2(1.f, 1.f), e.colour);
    } else if (e.fit == 2) { // nine-sliced: the corners e.edge pixels, the edges stretched one way, the middle both
        const float ex = e.edge < 0.f ? 0.f : e.edge < (max.x - min.x) * 0.5f ? e.edge : (max.x - min.x) * 0.5f;
        const float ey = e.edge < 0.f ? 0.f : e.edge < (max.y - min.y) * 0.5f ? e.edge : (max.y - min.y) * 0.5f;
        const float xs[4] = {min.x, min.x + ex, max.x - ex, max.x}, ys[4] = {min.y, min.y + ey, max.y - ey, max.y};
        const float us[4] = {0.f, e.slice, 1.f - e.slice, 1.f};
        for (int r = 0; r < 3; r++)
            for (int c = 0; c < 3; c++)
                dl->AddImage(ref, ImVec2(xs[c], ys[r]), ImVec2(xs[c + 1], ys[r + 1]), ImVec2(us[c], us[r]), ImVec2(us[c + 1], us[r + 1]),
                             e.colour);
    } else { // contained, centred
        const float k = (max.x - min.x) / (float)w < (max.y - min.y) / (float)h ? (max.x - min.x) / (float)w : (max.y - min.y) / (float)h;
        const ImVec2 size((float)w * k, (float)h * k), at(min.x + (max.x - min.x - size.x) * 0.5f, min.y + (max.y - min.y - size.y) * 0.5f);
        dl->AddImage(ref, at, ImVec2(at.x + size.x, at.y + size.y), ImVec2(0.f, 0.f), ImVec2(1.f, 1.f), e.colour);
    }
}

// ReSkate's plugin_overlay.cpp draw_plugins, for the shapes the overlay can show, at k = 1 (the plugins draw at 1080 lines).
extern "C" int rs_ui_shapes(const RsShape *s, int n, uint32_t *dst, int *x, int *y, int *w, int *h) {
    ensure_ready();
    ImGuiIO &io = ImGui::GetIO();
    io.DisplaySize = ImVec2(1920.f, 1080.f);
    io.DeltaTime = 1.f / 60.f;
    ImGui::NewFrame();
    ImDrawList *dl = ImGui::GetForegroundDrawList();
    ImFont *bold = debug_ui_menu_font_bold() ? debug_ui_menu_font_bold() : ImGui::GetFont();
    ImFont *body = debug_ui_menu_font_body() ? debug_ui_menu_font_body() : bold;
    ImFont *title = debug_ui_menu_font_title() ? debug_ui_menu_font_title() : bold;
    auto solid = [](uint32_t c) { return (c >> 24) >= 128; };
    int clips = 0;
    for (int i = 0; i < n; i++) {
        const RsShape &e = s[i];
        const ImVec2 a(e.x0, e.y0), b(e.x1, e.y1);
        if (e.kind == RS_SH_CLIP) {
            if (clips < 16)
                dl->PushClipRect(a, b, true), clips++;
            continue;
        }
        if (e.kind == RS_SH_UNCLIP) {
            if (clips > 0)
                dl->PopClipRect(), clips--;
            continue;
        }
        if (e.kind == RS_SH_GRADIENT) {
            if (solid(e.colours[0]) && solid(e.colours[1]) && solid(e.colours[2]) && solid(e.colours[3]))
                dl->AddRectFilledMultiColor(a, b, e.colours[0], e.colours[1], e.colours[2], e.colours[3]);
            continue;
        }
        if (e.kind == RS_SH_IMAGE) { // translucent ones too: the scratches are drawn at half
            if (e.colour >> 24)
                draw_image(dl, e, a, b);
            continue;
        }
        if (!solid(e.colour))
            continue;
        switch (e.kind) {
        case RS_SH_RECT:
            if (e.fill)
                dl->AddRectFilled(a, b, e.colour, e.rounding);
            else
                dl->AddRect(a, b, e.colour, e.rounding, 0, e.thickness);
            break;
        case RS_SH_LINE: dl->AddLine(a, b, e.colour, e.thickness); break;
        case RS_SH_CIRCLE:
            if (e.x1 <= 0.f)
                break;
            if (e.fill)
                dl->AddCircleFilled(a, e.x1, e.colour);
            else
                dl->AddCircle(a, e.x1, e.colour, 0, e.thickness);
            break;
        case RS_SH_TEXT: {
            // fonts: 0 bold, 1 body, 2 heading (the bold one here), 3 title, 4 title_large; a plugin's own: body
            ImFont *font = e.font == 1 || e.font >= 5 ? body : e.font >= 3 ? title : bold;
            const uint32_t shade = IM_COL32(0, 0, 0, (uint32_t)((float)(e.colour >> 24) * 0.75f));
            const float off = e.size * 0.06f > 1.f ? e.size * 0.06f : 1.f;
            ImVec2 at = a;
            if (e.wrap <= 0.f) {
                const float tw = font->CalcTextSizeA(e.size, FLT_MAX, 0.f, e.text).x;
                at.x -= e.align == 1 ? tw * 0.5f : e.align == 2 ? tw : 0.f;
            }
            if (e.shadow)
                dl->AddText(font, e.size, ImVec2(at.x + off, at.y + off), shade, e.text, nullptr, e.wrap);
            dl->AddText(font, e.size, at, e.colour, e.text, nullptr, e.wrap);
            break;
        }
        }
    }
    while (clips-- > 0)
        dl->PopClipRect();
    ImGui::Render();
    ImDrawData *dd = ImGui::GetDrawData();
    // The drawing's bounds on the screen, then the drawing moved to the image's top left.
    float bx0 = 1920.f, by0 = 1080.f, bx1 = 0.f, by1 = 0.f;
    for (int l = 0; l < dd->CmdListsCount; l++)
        for (const ImDrawVert &v : dd->CmdLists[l]->VtxBuffer) {
            bx0 = v.pos.x < bx0 ? v.pos.x : bx0, by0 = v.pos.y < by0 ? v.pos.y : by0;
            bx1 = v.pos.x > bx1 ? v.pos.x : bx1, by1 = v.pos.y > by1 ? v.pos.y : by1;
        }
    *x = clampi((int)bx0, 0, 1920), *y = clampi((int)by0, 0, 1080);
    // ponytail: a drawing past RS_LAYER_W x RS_LAYER_H is cut at its right and bottom; a bigger sheet if a plugin needs it
    *w = clampi(ceil_i(bx1) - *x, 0, RS_LAYER_W), *h = clampi(ceil_i(by1) - *y, 0, RS_LAYER_H);
    if (*w <= 0 || *h <= 0)
        return 0;
    const ImVec2 shift((float)*x, (float)*y);
    for (int l = 0; l < dd->CmdListsCount; l++) {
        ImDrawList *list = dd->CmdLists[l];
        for (ImDrawVert &v : list->VtxBuffer)
            v.pos.x -= shift.x, v.pos.y -= shift.y;
        for (ImDrawCmd &c : list->CmdBuffer)
            c.ClipRect.x -= shift.x, c.ClipRect.y -= shift.y, c.ClipRect.z -= shift.x, c.ClipRect.w -= shift.y;
    }
    memset(dst, 0, (size_t)RS_LAYER_W * (size_t)*h * sizeof(uint32_t));
    g_dst = dst, g_dst_w = RS_LAYER_W, g_dst_h = *h; // the stride
    render(dd);
    g_dst = g_stage, g_dst_w = RS_UI_W, g_dst_h = RS_UI_H;
    return 1;
}

// ---- pause-menu pages (Multiplayer, Mod Options, Mod Manager) ----
// ReSkate's layout (Extension/UI/Overlay/hub_page.cpp): the game keeps the frame (top bar, title, Back), this is drawn under the title:
// the page's own tabs at 286, the body from 385. The overlay writes pixels without reading the screen, so the panels are opaque.
static const char *const k_page_tabs0[] = {"STATUS", "SESSION BROWSER", "HOST SESSION", "VOICE"};
static const char *const k_page_tabs1[] = {"MAPS", "WORLD", "PARKS", "PLAYER", "ONLINE", "VISUALS", "BINDS"};
static int g_page_tab[3];
static volatile int g_travel_dest = -1;
static volatile uint64_t g_travel_due;
static int g_custom_shown[5]; // the custom map tiles drawn this frame (travel destination indexes), for their pictures
static int g_custom_shown_count;

// Ui thread, every tick: the trip chosen in Mod Options > MAPS starts once the pause menu has had time to close.
extern "C" void rs_ui_travel_tick(void) {
    if (g_travel_dest >= 0 && sceKernelGetProcessTime() >= g_travel_due) {
        travel_queue_destination(g_travel_dest);
        g_travel_dest = -1;
    }
}

// A map picture scaled to cover w x h (centre crop, bilinear), decoded once. R in the lowest byte, like g_page.
#define RS_MAP_W 320
#define RS_MAP_H 190
// The pictures come from the game's own files (game_map_picture); else a PNG file /data/OrbiSkate/maps/<slug>.png. A custom map's
// picture is its own loading screen, else its mod's icon.png (ReSkate Extension/Assets/map_icons.cpp), in one of 5 more slots: the custom row shows 5 at a time,
// and slot 5 + index % 5 tells them apart.
static const char *const k_map_slug[5] = {"isle_of_grom", "san_vansterdam", "stadium_1", "stadium_2", "super_ultra_mega_resort"};
#define RS_MAP_SLOTS 10
static uint32_t g_map_scaled[RS_MAP_SLOTS][RS_MAP_W * RS_MAP_H];
static int g_map_state[RS_MAP_SLOTS]; // 0 not loaded, 1 ready
static uint64_t g_map_tried[RS_MAP_SLOTS];

// A PNG file scaled into a slot; false if it cannot be read (4 MiB at most, ReSkate's icon limit).
static bool load_map_png(int slot, const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f)
        return false;
    fseek(f, 0, SEEK_END);
    const long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    unsigned char *file = size > 0 && size <= (4 << 20) ? (unsigned char *)malloc((size_t)size) : nullptr;
    const bool read = file && fread(file, 1, (size_t)size, f) == (size_t)size;
    fclose(f);
    int w, h, n;
    unsigned char *rgba = read ? stbi_load_from_memory(file, (int)size, &w, &h, &n, 4) : nullptr;
    free(file);
    if (!rgba)
        return false;
    const float k = fmaxf((float)RS_MAP_W / (float)w, (float)RS_MAP_H / (float)h); // cover
    for (int y = 0; y < RS_MAP_H; y++)
        for (int x = 0; x < RS_MAP_W; x++) {
            const float sx = ((float)x + .5f - RS_MAP_W * .5f) / k + (float)w * .5f - .5f;
            const float sy = ((float)y + .5f - RS_MAP_H * .5f) / k + (float)h * .5f - .5f;
            const int ix = clampi((int)floorf(sx), 0, w - 1), iy = clampi((int)floorf(sy), 0, h - 1);
            const int jx = clampi(ix + 1, 0, w - 1), jy = clampi(iy + 1, 0, h - 1);
            const float fx = fminf(fmaxf(sx - (float)ix, 0.f), 1.f), fy = fminf(fmaxf(sy - (float)iy, 0.f), 1.f);
            uint32_t out = 0xff000000u;
            for (int c = 0; c < 3; c++) {
                const float a = rgba[(iy * w + ix) * 4 + c] * (1 - fx) + rgba[(iy * w + jx) * 4 + c] * fx;
                const float b = rgba[(jy * w + ix) * 4 + c] * (1 - fx) + rgba[(jy * w + jx) * 4 + c] * fx;
                out |= (uint32_t)(a * (1 - fy) + b * fy + .5f) << (8 * c);
            }
            g_map_scaled[slot][y * RS_MAP_W + x] = out;
        }
    stbi_image_free(rgba);
    return true;
}

// A slot's picture at x0, y0, its middle `rows` rows (a custom tile is shorter than an official one).
static void blit_slot(int slot, int x0, int y0, int rows) {
    if (g_map_state[slot] != 1)
        return;
    const int skip = (RS_MAP_H - rows) / 2;
    for (int y = 0; y < rows; y++) {
        const int py = y0 + y;
        if (py < 0 || py >= RS_PAGE_H)
            continue;
        for (int x = 0; x < RS_MAP_W; x++)
            if (x0 + x >= 0 && x0 + x < RS_PAGE_W)
                g_page[py * RS_PAGE_W + x0 + x] = g_map_scaled[slot][(skip + y) * RS_MAP_W + x];
    }
}

static void blit_map(int i, int x0, int y0) {
    static int from_game[5]; // the picture came from the game's own files (they win over a PNG file)
    const uint64_t now = sceKernelGetProcessTime();
    if (!from_game[i] && game_map_picture(i, g_map_scaled[i]))
        from_game[i] = g_map_state[i] = 1;
    if (g_map_state[i] == 0 && now - g_map_tried[i] > 2000000u) { // no picture from the game yet: a PNG file
        g_map_tried[i] = now;
        char path[96];
        snprintf(path, sizeof(path), "/data/OrbiSkate/maps/%s.png", k_map_slug[i]);
        if (load_map_png(i, path))
            g_map_state[i] = 1;
    }
    blit_slot(i, x0, y0, RS_MAP_H);
}

// Custom map `dest` (a travel destination index): its own loading-screen picture, which game_textures.c writes from the mod's
// files, else its mod's icon.png; read once per time it scrolls into view, and again once the pictures are written.
static void blit_custom_map(int dest, int x0, int y0, int rows) {
    static int key[5] = {-1, -1, -1, -1, -1}, done;
    const int slot = 5 + dest % 5;
    if (!done && game_custom_pictures_done())
        done = 1, key[0] = key[1] = key[2] = key[3] = key[4] = -1;
    if (key[slot - 5] != dest) {
        key[slot - 5] = dest, g_map_state[slot] = 0;
        const char *mod = travel_destination_mod(dest);
        char path[192];
        snprintf(path, sizeof(path), "/data/OrbiSkate/maps/%s.png", travel_destination_id(dest));
        if (load_map_png(slot, path))
            g_map_state[slot] = 1;
        snprintf(path, sizeof(path), "/data/OrbiSkate/mods/%s/icon.png", mod);
        if (!g_map_state[slot] && *mod && load_map_png(slot, path))
            g_map_state[slot] = 1;
    }
    blit_slot(slot, x0, y0, rows);
}

// a + (b - a) * f / 256 per channel, opaque.
static uint32_t mix(uint32_t a, uint32_t b, int f) {
    const uint32_t rb = (((a & 0xff00ffu) * (uint32_t)(256 - f) + (b & 0xff00ffu) * (uint32_t)f) >> 8) & 0xff00ffu;
    const uint32_t g = (((a & 0xff00u) * (uint32_t)(256 - f) + (b & 0xff00u) * (uint32_t)f) >> 8) & 0xff00u;
    return 0xff000000u | rb | g;
}

extern "C" const uint32_t *rs_ui_page(int slot, int step, int online, uint32_t buttons, int lx, int ly, int rx, int ry, int fresh) {
    ensure_ready();
    static const char *const *const tabs[3] = {k_page_tabs0, k_page_tabs1, nullptr};
    static const int tab_count[3] = {4, 7, 0};
    slot = clampi(slot, 0, 2);
    if (tab_count[slot]) // R2 past the last tab comes back to the first, L2 before the first goes to the last
        g_page_tab[slot] = ((g_page_tab[slot] + step) % tab_count[slot] + tab_count[slot]) % tab_count[slot];
    const int tab = g_page_tab[slot];
    static int last_slot = -1, last_tab = -1;
    if (slot != last_slot || tab != last_tab)
        fresh = 1;
    last_slot = slot, last_tab = tab;
    ImGuiIO &io = ImGui::GetIO();
    io.DisplaySize = ImVec2((float)RS_PAGE_W, (float)RS_PAGE_H);
    static uint64_t last_us;
    const uint64_t now_us = sceKernelGetProcessTime();
    const float dt = last_us ? (float)(now_us - last_us) / 1e6f : 1.f / 60.f;
    last_us = now_us;
    io.DeltaTime = dt < 0.001f ? 0.001f : dt > 0.1f ? 0.1f : dt;
    feed_pad(io, buttons & ~0x300u, lx, ly); // L2 / R2 step the page's own tabs (above), not the focus
    {
        auto byte = [](int v) { return (uint8_t)clampi(128 + v * 128 / 1000, 0, 255); };
        Controller::Input::g_pad.buttons = buttons & ~0x300u;
        Controller::Input::g_pad.lx = byte(lx), Controller::Input::g_pad.ly = byte(ly);
        Controller::Input::g_pad.rx = byte(rx), Controller::Input::g_pad.ry = byte(ry);
    }
    ImGui::NewFrame();
    const bool native = (slot == 0 || (slot == 1 && tab >= 1)) && debug_ui_pause_page(slot, tab, fresh);
    ImDrawList *dl = ImGui::GetForegroundDrawList();
    ImFont *bold = debug_ui_menu_font_bold() ? debug_ui_menu_font_bold() : ImGui::GetFont();
    ImFont *body = debug_ui_menu_font_body() ? debug_ui_menu_font_body() : ImGui::GetFont();
    auto Y = [](float y) { return y - (float)RS_PAGE_Y; };
    auto rect = [&](float x0, float y0, float x1, float y1, ImU32 c, float r = 0.f) {
        dl->AddRectFilled(ImVec2(x0, Y(y0)), ImVec2(x1, Y(y1)), c, r);
    };
    auto text = [&](ImFont *f, float px, float x, float y, ImU32 c, const char *t) { dl->AddText(f, px, ImVec2(x, Y(y)), c, t); };
    auto width = [&](ImFont *f, float px, const char *t) { return f->CalcTextSizeA(px, FLT_MAX, 0.f, t).x; };
    const ImU32 white = IM_COL32(245, 245, 245, 255), dark = IM_COL32(28, 28, 30, 255), panel = IM_COL32(22, 22, 24, 255),
                grey = IM_COL32(150, 152, 158, 255), blue = IM_COL32(30, 110, 230, 255), sticky = IM_COL32(120, 114, 80, 255),
                ink = IM_COL32(20, 20, 22, 255);
    // The page's own tabs, L2 and R2 at their ends (they step through them), as the OrbiSkate menu's row.
    auto keycap = [&](float x0, const char *key) {
        const float w = width(bold, 18.f, key) + 14.f;
        rect(x0, 296.f, x0 + w, 318.f, white, 4.f);
        text(bold, 18.f, x0 + 7.f, 297.f, ink, key);
        return w;
    };
    float x = 70.f;
    if (tab_count[slot])
        keycap(70.f - 52.f, "L2");
    for (int i = 0; i < tab_count[slot]; i++) {
        const float w = width(bold, 24.f, tabs[slot][i]) + 44.f;
        const bool on = i == tab;
        rect(x, 286.f, x + w, 328.f, on ? white : dark);
        if (on)
            rect(x, 324.f, x + w, 328.f, blue);
        text(bold, 24.f, x + 22.f, 292.f, on ? ink : white, tabs[slot][i]);
        x += w + 8.f;
    }
    if (tab_count[slot])
        keycap(x + 4.f, "R2");
    if (native) { // the ONLINE page's body (Multiplayer, its session browser too), drawn by features/debug_ui/menu.cpp
    } else if (slot == 1 && tab == 0) { // maps
        text(bold, 26.f, 40.f, 372.f, white, "FIND YOUR SPOT");
        static const char *const maps[] = {"Isle of Grom", "San Vansterdam", "Stadium 1", "Stadium 2", "Super Ultra Mega Resort"};
        // travel catalog ids of the five official maps, in the order above
        static const char *const ids[] = {"location_isleofgrom", "location_bam", "location_stadium", "extra_sdm_int_002", "location_mpr"};
        static int focus, row, custom_focus, last_buttons, queued_at = -1, refused;
        if (fresh)
            focus = 0, row = 0, custom_focus = 0, refused = 0;
        const int press = buttons & ~last_buttons;
        last_buttons = buttons;
        // the CUSTOM MAPS row (reskate-levels.json of the enabled mods, travel.c): D-pad down / up between the rows
        const int custom_first = travel_custom_first(), customs = travel_destination_count() - custom_first;
        row = customs <= 0 ? 0 : (press & 0x40) ? 1 : (press & 0x10) ? 0 : row;
        const int step = ((press & 0x20) ? 1 : 0) - ((press & 0x80) ? 1 : 0); // D-pad right / left
        if (row == 0)
            focus = clampi(focus + step, 0, 4);
        else
            custom_focus = clampi(custom_focus + step, 0, customs - 1);
        if (press & 0x4000) { // Cross: go to the map
            int found = row ? custom_first + custom_focus : -1;
            for (int d = 0; !row && d < travel_destination_count() && found < 0; d++)
                if (!strcmp(travel_destination_id(d), ids[focus]))
                    found = d;
            // not from the paused game (the crash came after travelling with the pause menu up): Circle closes the menu, the trip starts
            // a moment later (rs_ui_travel_tick)
            refused = found < 0;
            queued_at = refused ? -1 : found;
            if (!refused) {
                g_travel_dest = found, g_travel_due = sceKernelGetProcessTime() + 900000u;
                overlay_pad_press_back();
            }
        }
        for (int i = 0; i < 5; i++) {
            const float mx = 40.f + (float)i * 335.f;
            if (row == 0 && i == focus) { // outline outside the picture (the picture is blitted over the tile after the render)
                rect(mx - 6.f, 404.f, mx + 326.f, 410.f, white);
                rect(mx - 6.f, 650.f, mx + 326.f, 656.f, white);
                rect(mx - 6.f, 404.f, mx, 656.f, white);
                rect(mx + 320.f, 404.f, mx + 326.f, 656.f, white);
            }
            rect(mx, 410.f, mx + 320.f, 600.f, IM_COL32(48, 52, 58, 255));
            rect(mx, 600.f, mx + 320.f, 650.f, dark);
            text(bold, 22.f, mx + 12.f, 612.f, white, maps[i]);
        }
        text(body, 20.f, 1200.f, 376.f, grey, refused ? "Cannot travel now (one is queued, or you are a session guest)"
                                                     : queued_at >= 0 ? "Travelling..." : "Cross: go to the map");
        text(bold, 26.f, 40.f, 690.f, white, "CUSTOM MAPS");
        if (customs <= 0)
            text(body, 22.f, 40.f, 740.f, grey, "No custom maps found.");
        // Five at a time, like the official row: the mod's icon.png (150 of its 190 rows, the page ends at 960) over a name band.
        g_custom_shown_count = 0;
        for (int i = 0, first = custom_focus > 4 ? custom_focus - 4 : 0; i < 5 && first + i < customs; i++) {
            const float mx = 40.f + (float)i * 335.f;
            if (row == 1 && first + i == custom_focus) {
                rect(mx - 6.f, 724.f, mx + 326.f, 730.f, white);
                rect(mx - 6.f, 920.f, mx + 326.f, 926.f, white);
                rect(mx - 6.f, 724.f, mx, 926.f, white);
                rect(mx + 320.f, 724.f, mx + 326.f, 926.f, white);
            }
            rect(mx, 730.f, mx + 320.f, 880.f, IM_COL32(48, 52, 58, 255));
            rect(mx, 880.f, mx + 320.f, 920.f, dark);
            text(bold, 22.f, mx + 12.f, 888.f, white, travel_destination_name(custom_first + first + i));
            g_custom_shown[g_custom_shown_count++] = custom_first + first + i;
        }
    } else if (slot == 2) { // mod manager
        rect(40.f, 395.f, 495.f, 445.f, white);
        text(body, 22.f, 52.f, 408.f, IM_COL32(120, 120, 124, 255), "Search mods");
        rect(40.f, 490.f, 1880.f, 950.f, panel);
        const char *msg = "No mods found.";
        text(body, 24.f, 40.f + (1840.f - width(body, 24.f, msg)) * 0.5f, 700.f, grey, msg);
    } else {
        text(bold, 26.f, 40.f, 400.f, white, tabs[slot][tab]);
        text(body, 22.f, 40.f, 450.f, grey, "Not ported yet.");
    }
    ImGui::Render();
    // ReSkate's page sits on a black backdrop (hub_page.cpp, 0.75 opacity). The overlay cannot blend with the live screen, so the
    // backdrop is the scene as it was when the page opened, darkened and blurred (overlay_page_scene, 120x68: a pixel per 16x16 block
    // of the screen), spread bilinearly over page rows 2..690 (overlay.c RS_BAND_Y0/Y1), down to just above the game's Back prompt.
    const uint32_t *scene = overlay_page_scene();
    memset(g_page, 0, sizeof(uint32_t) * RS_PAGE_W * RS_PAGE_H);
    for (int y = 2; y < 690 && overlay_page_backdrop(); y++) {
        uint32_t *row = g_page + y * RS_PAGE_W;
        if (!scene) {
            for (int x = 0; x < RS_PAGE_W; x++)
                row[x] = 0xff0e0e10u;
            continue;
        }
        uint32_t line[120]; // the scene's two rows around this one, mixed
        const int v = ((y + RS_PAGE_Y) * 2 + 1) * 8 - 128, v0 = v < 0 ? 0 : v >> 8, v1 = v0 + 1 < 68 ? v0 + 1 : 67, fv = v < 0 ? 0 : v & 255;
        for (int c = 0; c < 120; c++)
            line[c] = mix(scene[v0 * 120 + c], scene[v1 * 120 + c], fv);
        for (int x = 0; x < RS_PAGE_W; x++) {
            const int u = (x * 2 + 1) * 8 - 128, u0 = u < 0 ? 0 : u >> 8, u1 = u0 + 1 < 120 ? u0 + 1 : 119;
            row[x] = mix(line[u0], line[u1], u < 0 ? 0 : u & 255);
        }
    }
    g_dst = g_page, g_dst_w = RS_PAGE_W, g_dst_h = RS_PAGE_H;
    render(ImGui::GetDrawData());
    memset(g_page + 690 * RS_PAGE_W, 0, sizeof(uint32_t) * RS_PAGE_W * (RS_PAGE_H - 690)); // nothing under the backdrop: the game's Back prompt
    g_dst = g_stage, g_dst_w = RS_UI_W, g_dst_h = RS_UI_H;
    if (!native && slot == 1 && tab == 0) { // the map pictures, over the grey tiles
        for (int i = 0; i < 5; i++)
            blit_map(i, 40 + i * 335, 410 - RS_PAGE_Y);
        for (int i = 0; i < g_custom_shown_count; i++)
            blit_custom_map(g_custom_shown[i], 40 + i * 335, 730 - RS_PAGE_Y, 150);
    }
    return g_page;
}

extern "C" const uint32_t *rs_ui_frame(void) {
    static uint64_t last_us;
    static uint32_t last_buttons;
    static int last_lx, last_ly, last_rx, last_ry, live, idle;
    ensure_ready();
    ImGuiIO &io = ImGui::GetIO();
    uint64_t now = sceKernelGetProcessTime();
    bool reopened = now - last_us > 500000u; // the menu was closed in between
    // The image is copied on every flip but only redrawn when the pad moved (plus a few frames for ImGui's fades, and a floor of
    // 6 Hz for the online state): the rasterizer would otherwise run 60 times a second on the overlay thread for a still panel.
    uint32_t buttons;
    int lx, ly;
    overlay_pad_state(&buttons, &lx, &ly);
    int rx, ry;
    overlay_pad_right(&rx, &ry);
    if (buttons != last_buttons || lx != last_lx || ly != last_ly || rx != last_rx || ry != last_ry)
        live = 30;
    last_buttons = buttons, last_lx = lx, last_ly = ly, last_rx = rx, last_ry = ry;
    if (!reopened && g_ready && live <= 0 && ++idle < 10)
        return g_stage;
    idle = 0;
    live--;
    if (reopened)
        live = 30;
    float dt = reopened ? 1.f / 60.f : (float)(now - last_us) / 1e6f;
    last_us = now;
    io.DisplaySize = ImVec2((float)RS_UI_W, (float)RS_UI_H);
    io.DeltaTime = dt < 0.001f ? 0.001f : dt > 0.1f ? 0.1f : dt;
    feed_pad(io, buttons, lx, ly); // one pad read per frame: it also drains the presses latched since the last one
    // The menu reads Ex's controller context: same bit layout as the Orbis pad, sticks 0..255.
    {
        auto byte = [](int v) { return (uint8_t)clampi(128 + v * 128 / 1000, 0, 255); };
        Controller::Input::g_pad.buttons = buttons;
        Controller::Input::g_pad.lx = byte(lx), Controller::Input::g_pad.ly = byte(ly);
        Controller::Input::g_pad.rx = byte(rx), Controller::Input::g_pad.ry = byte(ry);
    }
    ImGui::NewFrame();
    debug_ui_menu_draw(reopened ? 1 : 0);
    if (debug_ui_menu_consume_close())
        overlay_menu_close();
    ImGui::Render();
    for (int i = 0; i < RS_UI_W * RS_UI_H; i++)
        g_stage[i] = 0xff0b0908u; // the menu's window colour (8, 9, 11), opaque; R in the lowest byte
    render(ImGui::GetDrawData());
    g_serial++;
    return g_stage;
}
