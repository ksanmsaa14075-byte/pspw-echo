// SPDX-License-Identifier: GPL-3.0-or-later
//
// Dear ImGui (third_party/imgui_orbis) with a CPU triangle rasterizer as renderer backend. The image is opaque: the window is drawn over a
// solid background, so the overlay thread only writes into the display buffer and never reads it (reads of video memory are slow).

#include "features/overlay/ui.h"

#include "imgui.h"

#include <string.h>

static uint32_t g_stage[RS_UI_W * RS_UI_H];
static bool g_ready;

static inline int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

static inline void blend(uint32_t *dst, uint32_t r, uint32_t g, uint32_t b, uint32_t a) {
    uint32_t d = *dst, ia = 255 - a;
    uint32_t dr = d & 0xff, dg = (d >> 8) & 0xff, db = (d >> 16) & 0xff;
    *dst = 0xff000000u | (((b * a + db * ia) / 255) << 16) | (((g * a + dg * ia) / 255) << 8) | ((r * a + dr * ia) / 255);
}

// Top-left fill rule: an edge exactly through a pixel centre belongs to one of the two triangles sharing it only.
static inline bool top_left(float dx, float dy) { return (dy == 0.f && dx > 0.f) || dy < 0.f; }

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
    float minx = a->pos.x < b->pos.x ? a->pos.x : b->pos.x, maxx = a->pos.x > b->pos.x ? a->pos.x : b->pos.x;
    float miny = a->pos.y < b->pos.y ? a->pos.y : b->pos.y, maxy = a->pos.y > b->pos.y ? a->pos.y : b->pos.y;
    minx = minx < c->pos.x ? minx : c->pos.x, maxx = maxx > c->pos.x ? maxx : c->pos.x;
    miny = miny < c->pos.y ? miny : c->pos.y, maxy = maxy > c->pos.y ? maxy : c->pos.y;
    int x0 = clampi((int)minx, cx0, cx1), x1 = clampi((int)maxx + 1, cx0, cx1);
    int y0 = clampi((int)miny, cy0, cy1), y1 = clampi((int)maxy + 1, cy0, cy1);
    // edge i is opposite vertex i: e0 = (b, c), e1 = (c, a), e2 = (a, b)
    const ImVec2 &pa = a->pos, &pb = b->pos, &pc = c->pos;
    bool tl0 = top_left(pc.x - pb.x, pc.y - pb.y), tl1 = top_left(pa.x - pc.x, pa.y - pc.y), tl2 = top_left(pb.x - pa.x, pb.y - pa.y);
    float inv = 1.f / area;
    for (int y = y0; y < y1; y++)
        for (int x = x0; x < x1; x++) {
            float px = (float)x + 0.5f, py = (float)y + 0.5f;
            float w0 = (pc.x - pb.x) * (py - pb.y) - (pc.y - pb.y) * (px - pb.x);
            float w1 = (pa.x - pc.x) * (py - pc.y) - (pa.y - pc.y) * (px - pc.x);
            float w2 = (pb.x - pa.x) * (py - pa.y) - (pb.y - pa.y) * (px - pa.x);
            if (w0 < 0.f || w1 < 0.f || w2 < 0.f || (w0 == 0.f && !tl0) || (w1 == 0.f && !tl1) || (w2 == 0.f && !tl2))
                continue;
            w0 *= inv, w1 *= inv, w2 *= inv;
            uint32_t ca = a->col, cb = b->col, cc = c->col;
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
                blend(&g_stage[y * RS_UI_W + x], (uint32_t)clampi((int)r, 0, 255), (uint32_t)clampi((int)g, 0, 255), (uint32_t)clampi((int)bl, 0, 255), ia);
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
            int cx0 = clampi((int)cmd->ClipRect.x, 0, RS_UI_W), cy0 = clampi((int)cmd->ClipRect.y, 0, RS_UI_H);
            int cx1 = clampi((int)cmd->ClipRect.z, 0, RS_UI_W), cy1 = clampi((int)cmd->ClipRect.w, 0, RS_UI_H);
            if (cx1 <= cx0 || cy1 <= cy0)
                continue;
            const ImTextureData *tex = (const ImTextureData *)(uintptr_t)cmd->GetTexID();
            for (unsigned t = 0; t + 2 < cmd->ElemCount; t += 3) {
                const ImDrawIdx *ix = idx + cmd->IdxOffset + t;
                raster_triangle(vtx[cmd->VtxOffset + ix[0]], vtx[cmd->VtxOffset + ix[1]], vtx[cmd->VtxOffset + ix[2]], tex, cx0, cy0, cx1, cy1);
            }
        }
    }
}

extern "C" const uint32_t *rs_ui_frame(void) {
    static unsigned frames;
    if (!g_ready) {
        ImGui::CreateContext();
        ImGuiIO &io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        ImGui::StyleColorsDark();
        ImGui::GetStyle().FontSizeBase = 22.f;
        g_ready = true;
    }
    ImGuiIO &io = ImGui::GetIO();
    io.DisplaySize = ImVec2((float)RS_UI_W, (float)RS_UI_H);
    io.DeltaTime = 1.f / 60.f;
    ImGui::NewFrame();
    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(ImVec2((float)RS_UI_W, (float)RS_UI_H));
    ImGui::Begin("OrbiSkate", nullptr, ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse);
    ImGui::Text("Overlay ok, frame %u", frames++);
    ImGui::Text("ImGui %s, software renderer", ImGui::GetVersion());
    ImGui::Separator();
    ImGui::TextWrapped("No GPU and no official SDK: the panel is drawn by the CPU into the displayed buffer.");
    ImGui::End();
    ImGui::Render();
    for (int i = 0; i < RS_UI_W * RS_UI_H; i++)
        g_stage[i] = 0xff1c1818u;
    render(ImGui::GetDrawData());
    return g_stage;
}
