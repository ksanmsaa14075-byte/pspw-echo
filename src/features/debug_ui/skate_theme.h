#pragma once
/* OrbiSkate port of ReSkate Extension/UI/skate_theme.h — colours + ImGui widget look
 * sampled from skate.'s HUB. No PC launcher deps. */

#include "imgui.h"

#include <math.h>
#include <stddef.h>
#include <stdint.h>

namespace orbiskate {
namespace skate_theme {

inline constexpr ImU32 tile = IM_COL32(26, 26, 26, 240);
inline constexpr ImU32 tile_grey = IM_COL32(45, 45, 47, 240);
inline constexpr ImU32 tile_light = IM_COL32(61, 62, 66, 240);
inline constexpr ImU32 blue = IM_COL32(1, 131, 255, 255);
inline constexpr ImU32 blue_hover = IM_COL32(40, 152, 255, 255);
inline constexpr ImU32 blue_active = IM_COL32(0, 110, 215, 255);
inline constexpr ImU32 black = IM_COL32(0, 0, 0, 255);
inline constexpr ImU32 white = IM_COL32(245, 245, 245, 255);
inline constexpr ImU32 grey_text = IM_COL32(150, 152, 158, 255);
inline constexpr ImU32 bar = IM_COL32(255, 177, 11, 255);
inline constexpr ImU32 ink = IM_COL32(26, 26, 26, 255);
inline constexpr ImU32 sidebar_bg = IM_COL32(10, 10, 11, 250);
inline constexpr ImU32 window_bg = IM_COL32(18, 18, 19, 246);

inline void rotate_since(ImDrawList *draw, int start, float degrees, ImVec2 centre) {
    const float radians = degrees * 0.01745329251f;
    const float s = sinf(radians);
    const float c = cosf(radians);
    for (int i = start; i < draw->VtxBuffer.Size; ++i) {
        ImVec2 &p = draw->VtxBuffer[i].pos;
        const float dx = p.x - centre.x;
        const float dy = p.y - centre.y;
        p.x = centre.x + dx * c - dy * s;
        p.y = centre.y + dx * s + dy * c;
    }
}

/* Flat square high-contrast widgets — same palette as ReSkate. */
inline void apply_style(void) {
    ImGuiStyle &st = ImGui::GetStyle();
    st.WindowRounding = 0.0f;
    st.ChildRounding = 0.0f;
    st.FrameRounding = 0.0f;
    st.PopupRounding = 0.0f;
    st.ScrollbarRounding = 0.0f;
    st.GrabRounding = 0.0f;
    st.TabRounding = 0.0f;
    st.WindowBorderSize = 0.0f;
    st.FrameBorderSize = 0.0f;
    st.WindowPadding = ImVec2(0.0f, 0.0f);
    st.FramePadding = ImVec2(10.0f, 6.0f);
    st.ItemSpacing = ImVec2(10.0f, 8.0f);
    st.ItemInnerSpacing = ImVec2(8.0f, 4.0f);
    st.ScrollbarSize = 12.0f;
    st.GrabMinSize = 12.0f;

    ImVec4 *c = st.Colors;
    c[ImGuiCol_Text] = ImGui::ColorConvertU32ToFloat4(white);
    c[ImGuiCol_TextDisabled] = ImGui::ColorConvertU32ToFloat4(grey_text);
    c[ImGuiCol_WindowBg] = ImGui::ColorConvertU32ToFloat4(window_bg);
    c[ImGuiCol_ChildBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_PopupBg] = ImGui::ColorConvertU32ToFloat4(IM_COL32(26, 26, 26, 252));
    c[ImGuiCol_Border] = ImGui::ColorConvertU32ToFloat4(tile_light);
    c[ImGuiCol_FrameBg] = ImGui::ColorConvertU32ToFloat4(tile_grey);
    c[ImGuiCol_FrameBgHovered] = ImGui::ColorConvertU32ToFloat4(tile_light);
    c[ImGuiCol_FrameBgActive] = ImGui::ColorConvertU32ToFloat4(IM_COL32(72, 73, 78, 255));
    c[ImGuiCol_TitleBg] = ImGui::ColorConvertU32ToFloat4(ink);
    c[ImGuiCol_TitleBgActive] = ImGui::ColorConvertU32ToFloat4(ink);
    c[ImGuiCol_Button] = ImGui::ColorConvertU32ToFloat4(tile_grey);
    c[ImGuiCol_ButtonHovered] = ImGui::ColorConvertU32ToFloat4(tile_light);
    c[ImGuiCol_ButtonActive] = ImGui::ColorConvertU32ToFloat4(blue_active);
    c[ImGuiCol_Header] = ImGui::ColorConvertU32ToFloat4(tile_light);
    c[ImGuiCol_HeaderHovered] = ImGui::ColorConvertU32ToFloat4(IM_COL32(72, 73, 78, 255));
    c[ImGuiCol_HeaderActive] = ImGui::ColorConvertU32ToFloat4(blue_active);
    c[ImGuiCol_CheckMark] = ImGui::ColorConvertU32ToFloat4(blue);
    c[ImGuiCol_SliderGrab] = ImGui::ColorConvertU32ToFloat4(blue);
    c[ImGuiCol_SliderGrabActive] = ImGui::ColorConvertU32ToFloat4(white);
    c[ImGuiCol_Separator] = ImGui::ColorConvertU32ToFloat4(tile_light);
    c[ImGuiCol_ScrollbarBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_ScrollbarGrab] = ImGui::ColorConvertU32ToFloat4(tile_light);
    c[ImGuiCol_ScrollbarGrabHovered] = ImGui::ColorConvertU32ToFloat4(IM_COL32(104, 108, 112, 255));
    c[ImGuiCol_ScrollbarGrabActive] = ImGui::ColorConvertU32ToFloat4(blue);
    c[ImGuiCol_NavHighlight] = ImGui::ColorConvertU32ToFloat4(blue);
    c[ImGuiCol_TextSelectedBg] = ImGui::ColorConvertU32ToFloat4(IM_COL32(1, 131, 255, 110));
}

inline void push_primary_button(void) {
    ImGui::PushStyleColor(ImGuiCol_Button, ImGui::ColorConvertU32ToFloat4(blue));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImGui::ColorConvertU32ToFloat4(blue_hover));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImGui::ColorConvertU32ToFloat4(blue_active));
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(black));
}
inline void pop_primary_button(void) { ImGui::PopStyleColor(4); }

} // namespace skate_theme
} // namespace orbiskate
