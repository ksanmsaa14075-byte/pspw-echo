#include "menu.h"
#include "controller.h"
#include "debug_ui.h"
#include "skate_theme.h"

extern "C" {
#include "core/config.h"
#include "features/profile/save_db.h"
#include "features/progression/bus_stops.h"
#include "features/progression/travel.h"
#include "features/skater/noclip.h"
#include "features/skater/no_bail.h"
#include "features/skater/dark_pop.h"
#include "features/skater/freecam.h"
#include "features/skater/first_person.h"
#include "features/skater/skater_api.h"
#include "features/skater/score_hud.h"
#include "features/render/fps60.h"
float overlay_flip_rate(void); // features/overlay/overlay.c
// features/online/online.c
int online_state(void);
int online_slot(void);
const char *online_pairing_code(void);
int online_request_create(const char *name, int capacity, const char *map, const char *password);
void online_request_leave(void);
}

#include "imgui.h"

#include <stdio.h>
#include <string.h>

using Controller::Input::BUTTON_CIRCLE;
using Controller::Input::BUTTON_CROSS;
using Controller::Input::BUTTON_DOWN;
using Controller::Input::BUTTON_L1;
using Controller::Input::BUTTON_R1;
using Controller::Input::BUTTON_SQUARE;
using Controller::Input::BUTTON_UP;
using Controller::Input::g_pad;
using namespace orbiskate::skate_theme;

enum Page {
    PAGE_HOME = 0,
    PAGE_MAP,
    PAGE_BUILD,
    PAGE_SKATER,
    PAGE_SANDBOX,
    PAGE_ADDONS,
    PAGE_ONLINE,
    PAGE_PROGRESS,
    PAGE_MODS,
    PAGE_SETTINGS,
    PAGE_COUNT
};

enum Focus {
    FOCUS_RAIL = 0, /* D-pad picks a page; Cross opens it */
    FOCUS_PAGE = 1  /* Page body active; Circle returns to rail */
};

static const char *const k_page_names[PAGE_COUNT] = {
    "HOME", "MAP", "BUILD", "SKATER", "SANDBOX", "ADDONS", "ONLINE", "PROGRESS", "MODS", "SETTINGS"};

static const char *const k_page_subtitles[PAGE_COUNT] = {
    "Everything, a button away.",
    "Pick your spot. Set the vibe.",
    "Make the park yours.",
    "Ride it your way.",
    "Tune it. Drill it.",
    "What OrbiSkate adds to skate.",
    "Bring your crew.",
    "Pick up where you want.",
    "Bring your own.",
    "Your controls, your screen.",
};

static int s_want_close;
static int s_page;
static int s_cursor; /* rail highlight */
static int s_focus;
static int s_l1_held, s_r1_held;
static int s_up_held, s_down_held;
static int s_cross_held, s_circle_held;
static int s_shoulders_armed;
static int s_page_focus_pending; /* focus first widget after Cross opens a page */
static int s_page_nav_gate;      /* wait for Cross release so Activate doesn't fire on enter */

extern "C" int debug_ui_menu_consume_close(void) {
    int v = s_want_close;
    s_want_close = 0;
    return v;
}

static const char *group_of(int page) {
    switch (page) {
    case PAGE_MAP:
        return "PLAY";
    case PAGE_SKATER:
        return "RIDE";
    case PAGE_ADDONS:
        return "EXTRAS";
    case PAGE_ONLINE:
        return "CREW";
    case PAGE_MODS:
        return "SYSTEM";
    default:
        return nullptr;
    }
}

static int edge(int down, int *held) {
    const int e = down && !*held;
    *held = down;
    return e;
}

static void draw_wordmark(ImDrawList *dl, ImVec2 at) {
    dl->AddText(ImGui::GetFont(), 24.0f, ImVec2(at.x + 1.5f, at.y + 2.0f), IM_COL32(0, 0, 0, 180), "ORBISKATE");
    dl->AddText(ImGui::GetFont(), 24.0f, at, white, "ORBISKATE");
    const ImVec2 ext = ImGui::GetFont()->CalcTextSizeA(24.0f, FLT_MAX, 0.0f, "ORBISKATE");
    dl->AddRectFilled(ImVec2(at.x, at.y + ext.y + 3.0f), ImVec2(at.x + ext.x * 0.55f, at.y + ext.y + 6.0f), bar);
}

static void draw_page_title(ImDrawList *dl, ImVec2 at, const char *title, const char *subtitle) {
    dl->AddText(ImGui::GetFont(), 30.0f, ImVec2(at.x + 1.5f, at.y + 2.0f), IM_COL32(0, 0, 0, 160), title);
    dl->AddText(ImGui::GetFont(), 30.0f, at, white, title);
    if (subtitle && subtitle[0]) {
        const ImVec2 ext = ImGui::GetFont()->CalcTextSizeA(30.0f, FLT_MAX, 0.0f, title);
        dl->AddText(ImGui::GetFont(), 13.0f, ImVec2(at.x + ext.x + 14.0f, at.y + 11.0f), grey_text, subtitle);
    }
}

static void info_row(const char *label, const char *value) {
    const float x0 = ImGui::GetCursorPosX();
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(grey_text));
    ImGui::TextUnformatted(label);
    ImGui::PopStyleColor();
    ImGui::SameLine(0.0f, 0.0f);
    ImGui::SetCursorPosX(x0 + 210.0f);
    ImGui::TextUnformatted(value);
}

static int page_nav_allowed(void) {
    /* D-pad always walks page widgets after Cross opens a tab (mouse is optional cursor). */
    return s_focus == FOCUS_PAGE;
}

static void claim_page_item_focus(void) {
    if (!s_page_focus_pending)
        return;
    ImGui::SetItemDefaultFocus();
    s_page_focus_pending = 0;
}

static void begin_card(const char *title, const char *subtitle) {
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImGui::ColorConvertU32ToFloat4(tile));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(18.0f, 14.0f));
    /* Flatten so D-pad walks checkboxes across cards; NoNav while rail / mouse mode. */
    const ImGuiChildFlags child_flags = ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_AlwaysUseWindowPadding |
                                        (page_nav_allowed() ? ImGuiChildFlags_NavFlattened : ImGuiChildFlags_None);
    const ImGuiWindowFlags card_flags = page_nav_allowed() ? ImGuiWindowFlags_None : ImGuiWindowFlags_NoNav;
    ImGui::BeginChild(title, ImVec2(0.0f, 0.0f), child_flags, card_flags);
    ImGui::PushItemFlag(ImGuiItemFlags_NoNav, true);
    ImGui::TextUnformatted(title);
    if (subtitle && subtitle[0]) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(grey_text));
        ImGui::TextWrapped("%s", subtitle);
        ImGui::PopStyleColor();
    }
    ImGui::PopItemFlag();
    ImGui::Spacing();
}

static void end_card(void) {
    /* Accent drawn inside the child (clipped) — drawing on the parent after
     * EndChild left a tall blue streak down the panel when pages changed. */
    {
        const ImVec2 wp = ImGui::GetWindowPos();
        const ImVec2 ws = ImGui::GetWindowSize();
        ImDrawList *dl = ImGui::GetWindowDrawList();
        dl->PushClipRect(wp, ImVec2(wp.x + ws.x, wp.y + ws.y), true);
        dl->AddRectFilled(wp, ImVec2(wp.x + 3.0f, wp.y + ws.y), blue);
        dl->PopClipRect();
    }
    ImGui::Spacing();
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
    ImGui::Dummy(ImVec2(0.0f, 10.0f));
}

/* A row of sub-category tabs, as ReSkate's category_tabs: L2 / R2 step them, Cross on one opens it. */
static int s_tabs[PAGE_COUNT];
static int category_tabs(const char *const *labels, int count) {
    int &sel = s_tabs[s_page];
    if (sel < 0 || sel >= count)
        sel = 0;
    if (page_nav_allowed()) {
        if (ImGui::IsKeyPressed(ImGuiKey_GamepadL2, false))
            sel = (sel + count - 1) % count;
        if (ImGui::IsKeyPressed(ImGuiKey_GamepadR2, false))
            sel = (sel + 1) % count;
    }
    for (int i = 0; i < count; i++) {
        if (i)
            ImGui::SameLine();
        const bool on = i == sel;
        if (on)
            push_primary_button();
        if (ImGui::Button(labels[i]))
            sel = i;
        if (on)
            pop_primary_button();
    }
    ImGui::Dummy(ImVec2(0.0f, 6.0f));
    return sel;
}

static void draw_home_page(void) {
    RsDebugUiStatus st = {};
    rs_debug_ui_fill_status(&st);
    char buf[96];

    begin_card("STATUS", "Offline boot diagnostics");
    snprintf(buf, sizeof(buf), "%llu ms", (unsigned long long)st.elapsed_ms);
    info_row("Uptime", buf);
    info_row("client_tick", st.client_tick_hooked ? "hooked" : "no");
    info_row("menu_execute", st.exec_hook_installed ? "hooked" : "no");
    info_row("menu_expression", st.menu_hook_installed ? "hooked" : "no");
    snprintf(buf, sizeof(buf), "0x%llx", (unsigned long long)st.client_ptr);
    info_row("Client", buf);
    snprintf(buf, sizeof(buf), "0x%08x", g_pad.buttons);
    info_row("Pad", buf);
    end_card();

    begin_card("CONTROLS", nullptr);
    ImGui::BulletText("D-pad — move rail highlight");
    ImGui::BulletText("Cross — open highlighted page");
    ImGui::BulletText("Circle — back to rail / close");
    ImGui::BulletText("Square + left stick — move window");
    ImGui::BulletText("Cross on a tab — then D-pad / Cross for that page");
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(grey_text));
    ImGui::TextWrapped("MAP, PROGRESS, BUILD, SKATER, ONLINE and SETTINGS are live. Other pages stay stubs.");
    ImGui::PopStyleColor();
    end_card();
}

static void draw_stub_page(const char *feature, const char *pc_note) {
    begin_card(feature, "Coming to OrbiSkate — not wired on PS4 yet");
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(grey_text));
    ImGui::TextWrapped("%s", pc_note);
    ImGui::PopStyleColor();
    ImGui::Spacing();
    ImGui::BeginDisabled(true);
    bool off = false;
    ImGui::Checkbox("Enable when ready", &off);
    ImGui::EndDisabled();
    ImGui::Spacing();
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(grey_text));
    ImGui::TextUnformatted("Circle — back to page list");
    ImGui::PopStyleColor();
    end_card();
}

static void draw_online_page(void) {
    int state = online_state();
    const char *code = online_pairing_code();
    begin_card("SESSION", "Custom sessions on ReSkateServer");
    if (code) {
        ImGui::Text("Link code: %s", code);
        ImGui::TextWrapped("Type it on api.orbiskate.interverti.fr while logged in. Waiting...");
    } else if (state == 2) {
        ImGui::TextUnformatted("Joining...");
    } else if (state == 3) {
        ImGui::Text("In a session, slot %d", online_slot());
        if (ImGui::Button("Leave session"))
            online_request_leave();
        claim_page_item_focus();
    } else {
        ImGui::TextUnformatted(state == 1 ? "Online: linked" : "Online: not started");
        push_primary_button();
        if (ImGui::Button("Create session"))
            online_request_create("OrbiSkate", 8, "", "");
        pop_primary_button();
        claim_page_item_focus();
    }
    end_card();
}

static void cfg_toggle(const char *label, const char *hint, const char *key) {
    bool on = cfg_enabled(key) != 0;
    if (ImGui::Checkbox(label, &on))
        cfg_set(key, on ? 1 : 0);
    claim_page_item_focus();
    if (hint && hint[0]) {
        ImGui::PushItemFlag(ImGuiItemFlags_NoNav, true);
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(grey_text));
        ImGui::TextWrapped("%s", hint);
        ImGui::PopStyleColor();
        ImGui::PopItemFlag();
    }
}

static void draw_map_page(void) {
    begin_card("TRAVEL", "Ferry maps + dump extras (SDM Int B, FTUE). Loads Root + level.");
    if (!cfg_enabled("local_travel")) {
        ImGui::PushItemFlag(ImGuiItemFlags_NoNav, true);
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(grey_text));
        ImGui::TextWrapped("local_travel is off (config.ini).");
        ImGui::PopStyleColor();
        ImGui::PopItemFlag();
    } else {
        const int n = travel_destination_count();
        if (n <= 0) {
            ImGui::TextUnformatted("No destinations for this game version.");
        } else {
            ImGui::PushItemFlag(ImGuiItemFlags_NoNav, true);
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(grey_text));
            ImGui::TextWrapped("Use in-world after splash. Extras past San Van Open are experimental.");
            ImGui::PopStyleColor();
            ImGui::PopItemFlag();
            ImGui::Spacing();
            for (int i = 0; i < n; i++) {
                ImGui::PushID(i);
                if (ImGui::Button(travel_destination_name(i), ImVec2(-1.0f, 0.0f))) {
                    if (!travel_queue_destination(i))
                        ImGui::OpenPopup("travel-fail");
                }
                claim_page_item_focus();
                ImGui::PushItemFlag(ImGuiItemFlags_NoNav, true);
                ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(grey_text));
                ImGui::TextUnformatted(travel_destination_id(i));
                ImGui::PopStyleColor();
                ImGui::PopItemFlag();
                ImGui::Spacing();
                ImGui::PopID();
            }
            if (ImGui::BeginPopup("travel-fail")) {
                ImGui::TextUnformatted("Travel not queued (hook off or bad index).");
                ImGui::EndPopup();
            }
        }
    }
    end_card();
}

static void draw_build_page(void) {
    begin_card("PLACEMENTS", "Save and restore placed objects (objects.sqlite3)");
    cfg_toggle("Save and restore placed objects",
               "local_placements — friend's offline placements path. Needs a map load to apply.",
               "local_placements");
    cfg_toggle("Log placement events", "log_placements — verbose placement hooks.", "log_placements");
    end_card();

    begin_card("NOT YET", nullptr);
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(grey_text));
    ImGui::TextWrapped("Park editor viewport and park mods — PC-only for now.");
    ImGui::PopStyleColor();
    end_card();
}

static void draw_progress_page(void) {
    static const char *const k_tabs[] = {"CHALLENGES", "BUS STOPS", "PROFILE"};
    const int tab = category_tabs(k_tabs, 3);
    if (tab == 2) {
        begin_card("DISTRICTS", "Neighborhood ranks");
        cfg_toggle("Keep all districts maxed",
                   "unlock_neighborhoods — default ON with friend's offline build.",
                   "unlock_neighborhoods");
        end_card();
    }
    if (tab == 1) {
        begin_card("BUS STOPS", nullptr);
        bool bus = cfg_enabled("unlock_bus_stops") != 0;
        if (ImGui::Checkbox("Unlock all bus stops", &bus)) {
            cfg_set("unlock_bus_stops", bus ? 1 : 0);
            if (bus)
                unlock_bus_stops();
        }
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(grey_text));
        ImGui::TextWrapped("unlock_bus_stops — default ON. Turning on again grants any missing stop entitlements.");
        ImGui::PopStyleColor();
        end_card();
    }
    if (tab == 0) {
        begin_card("CHALLENGES", nullptr);
        cfg_toggle("Local challenges", "local_challenges — catalog + save progress.", "local_challenges");
        cfg_toggle("Start every goal completed",
                   "complete_challenges — marks every criterion done in-game (all districts). Takes effect next tick.",
                   "complete_challenges");
        if (cfg_enabled("local_challenges") && save_db_ready()) {
            const SaveDbChallenge *list = nullptr;
            int total = save_db_challenges(&list);
            if (total < 0)
                ImGui::TextUnformatted("Catalog still loading…");
            else if (total == 0)
                ImGui::TextUnformatted("No challenges.json on console.");
            else {
                const int force = cfg_enabled("complete_challenges") != 0;
                int fully = 0;
                for (int i = 0; i < total; i++) {
                    if (force) {
                        if (list[i].goal_count > 0)
                            fully++;
                        continue;
                    }
                    int done = 0;
                    for (int g = 0; g < list[i].goal_count; g++)
                        if (save_db_challenge_goal_done(list[i].id, list[i].goals[g].id))
                            done++;
                    if (list[i].goal_count > 0 && done >= list[i].goal_count)
                        fully++;
                }
                char summary[96];
                snprintf(summary, sizeof(summary),
                         force ? "%d challenges, %d fully complete (complete_challenges)"
                               : "%d challenges, %d fully complete (saved)",
                         total, fully);
                ImGui::TextUnformatted(summary);
                const ImGuiWindowFlags list_flags = page_nav_allowed() ? ImGuiWindowFlags_None : ImGuiWindowFlags_NoNav;
                ImGui::BeginChild("challenge-list", ImVec2(0.0f, 180.0f), ImGuiChildFlags_Borders, list_flags);
                const int show = total < 40 ? total : 40;
                for (int i = 0; i < show; i++) {
                    int done = 0;
                    if (force)
                        done = list[i].goal_count;
                    else {
                        for (int g = 0; g < list[i].goal_count; g++)
                            if (save_db_challenge_goal_done(list[i].id, list[i].goals[g].id))
                                done++;
                    }
                    ImGui::Text("%s  %d/%d", list[i].id, done, list[i].goal_count);
                }
                if (total > show)
                    ImGui::TextDisabled("…and %d more", total - show);
                ImGui::EndChild();
            }
        }
        end_card();
    }
    if (tab == 2) {
        begin_card("RIP SCORE", "Read-only on console for now (save has no write path yet)");
        if (!save_db_ready()) {
            ImGui::TextUnformatted("Save DB not ready.");
        } else {
            SaveDbRipScore rip = {};
            int rc = save_db_rip_score(&rip);
            if (rc < 0)
                ImGui::TextUnformatted("Loading…");
            else if (rc == 0)
                ImGui::TextUnformatted("No saved RIP score row.");
            else {
                char buf[96];
                snprintf(buf, sizeof(buf), "%lld", (long long)rip.score);
                info_row("Score", buf);
                snprintf(buf, sizeof(buf), "%lld", (long long)rip.cap);
                info_row("Cap", buf);
                snprintf(buf, sizeof(buf), "%d", rip.level);
                info_row("Level", buf);
            }
        }
        end_card();
    }
}

static void draw_skater_page(void) {
    RsNoclipStatus nc = {};
    rs_noclip_fill_status(&nc);
    char buf[96];

    static const char *const k_tabs[] = {"FREECAM", "FIRST PERSON", "CHEATS", "TIME", "STATS"};
    const int tab = category_tabs(k_tabs, 5);
    if (tab == 0) {
        begin_card("FREECAM", "Detach the camera and explore. Untested on console.");
        bool flight = rs_freecam_requested() != 0;
        if (ImGui::Checkbox("Freecam", &flight))
            rs_freecam_request(flight ? 1 : 0);
        claim_page_item_focus();
        bool block = rs_freecam_block_input() != 0;
        if (ImGui::Checkbox("Block Input (controller flies the Freecam)", &block))
            rs_freecam_set_block_input(block ? 1 : 0);

        float speed = rs_freecam_speed();
        if (ImGui::SliderFloat("Flight speed (m/s)", &speed, 0.6f, 1500.0f, "%.1f", ImGuiSliderFlags_Logarithmic))
            rs_freecam_set_speed(speed);

        const float custom = rs_freecam_fov();
        float fov = custom > 0 ? custom : rs_freecam_game_fov() > 0 ? rs_freecam_game_fov() : 55.0f;
        if (ImGui::SliderFloat("Freecam FOV", &fov, 40.0f, 120.0f, "%.0f"))
            rs_freecam_set_fov(fov);
        ImGui::SameLine();
        ImGui::BeginDisabled(custom <= 0);
        if (ImGui::Button("Game FOV"))
            rs_freecam_set_fov(0.0f);
        ImGui::EndDisabled();

        ImGui::Spacing();
        info_row("status", rs_freecam_status());
        info_row("Teleport to Freecam", "not ported (no teleport native on PS4)");
        ImGui::PushItemFlag(ImGuiItemFlags_NoNav, true);
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(grey_text));
        ImGui::TextWrapped("Close the menu to fly. Left stick moves, right stick looks, R2 / L2 up / down, L3 boost (x4).");
        ImGui::PopStyleColor();
        ImGui::PopItemFlag();
        end_card();
    }
    if (tab == 1) {
        RsFirstPersonStatus fp = {};
        rs_first_person_fill_status(&fp);
        RsFirstPersonSettings *set = rs_first_person_settings();
        begin_card("FIRST PERSON", "See the world through the skater's eyes");
        ImGui::PushItemFlag(ImGuiItemFlags_NoNav, true);
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(grey_text));
        ImGui::TextWrapped("Starts OFF each boot. Takes the game's FreeCamera and places it at the skater's eyes; the skater "
                           "keeps its controls. Waits while Freecam holds the camera (and Freecam waits for it). Untested on console.");
        ImGui::PopStyleColor();
        ImGui::PopItemFlag();

        bool on = rs_first_person() != 0;
        ImGui::BeginDisabled(!fp.allowed);
        if (ImGui::Checkbox("First person", &on))
            rs_first_person_set(on ? 1 : 0);
        claim_page_item_focus();
        ImGui::EndDisabled();

        int fov = (int)(set->fov > 0 ? set->fov : fp.game_fov > 0 ? fp.game_fov : 55.0f);
        if (ImGui::SliderInt("FOV (degrees)", &fov, 40, 120, "%d", ImGuiSliderFlags_AlwaysClamp))
            set->fov = (float)fov;
        claim_page_item_focus();

        bool stabilize = set->stabilize != 0, flips = set->follow_flips != 0, hide = set->hide_head != 0;
        if (ImGui::Checkbox("True first person", &stabilize))
            set->stabilize = stabilize;
        claim_page_item_focus();
        ImGui::BeginDisabled(!stabilize);
        ImGui::SliderFloat("Smoothing", &set->smoothing, 0, 100, "%.0f%%", ImGuiSliderFlags_AlwaysClamp);
        claim_page_item_focus();
        ImGui::SliderFloat("Head nod (up / down)", &set->head_pitch, 0, 100, "%.0f%%", ImGuiSliderFlags_AlwaysClamp);
        claim_page_item_focus();
        ImGui::SliderFloat("Head tilt (horizon roll)", &set->head_roll, 0, 100, "%.0f%%", ImGuiSliderFlags_AlwaysClamp);
        claim_page_item_focus();
        ImGui::SliderFloat("Head bob", &set->bob, 0, 100, "%.0f%%", ImGuiSliderFlags_AlwaysClamp);
        claim_page_item_focus();
        if (ImGui::Checkbox("Follow flips", &flips))
            set->follow_flips = flips;
        claim_page_item_focus();
        ImGui::EndDisabled();
        if (ImGui::Checkbox("Hide head", &hide))
            set->hide_head = hide;
        claim_page_item_focus();

        ImGui::TextUnformatted("Position offset, metres from the head");
        static const char *const k_offset[] = {"Right", "Up", "Forward"}, *const k_rotation[] = {"Pitch", "Yaw", "Roll"};
        for (int i = 0; i < 3; i++) {
            ImGui::SliderFloat(k_offset[i], &set->offset[i], -3, 3, "%.3f", ImGuiSliderFlags_AlwaysClamp);
            claim_page_item_focus();
        }
        ImGui::TextUnformatted("Rotation offset, degrees");
        for (int i = 0; i < 3; i++) {
            ImGui::SliderFloat(k_rotation[i], &set->rotation[i], -180, 180, "%.1f", ImGuiSliderFlags_AlwaysClamp);
            claim_page_item_focus();
        }
        if (ImGui::Button("Reset settings"))
            rs_first_person_reset_settings();
        claim_page_item_focus();

        ImGui::Spacing();
        info_row("allowed", fp.allowed ? "yes" : "no (first_person=0)");
        info_row("camera", fp.active ? "ours (FreeCamera)" : "game");
        info_row("local skater", fp.skater ? "seen" : "not seen");
        snprintf(buf, sizeof(buf), "%u", fp.mode);
        info_row("camera mode", buf);
        info_row("status", fp.status[0] ? fp.status : "-");
        end_card();
    }
    if (tab == 2) {
        begin_card("NOCLIP", "ReSkate-style velocity flight");
        ImGui::PushItemFlag(ImGuiItemFlags_NoNav, true);
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(grey_text));
        ImGui::TextWrapped(
            "Starts OFF each boot. Character only — never the board. Does nothing while riding "
            "(status: hop off). Close menu, then LS relative to facing, L2/R2 down/up, L3 boost. "
            "Idle holds altitude. Right stick scrolls this page.");
        ImGui::PopStyleColor();
        ImGui::PopItemFlag();

        bool fly = rs_skater_noclip() != 0;
        if (ImGui::Checkbox("Noclip", &fly))
            rs_skater_set_noclip(fly ? 1 : 0);
        claim_page_item_focus();

        float speed = rs_skater_fly_speed();
        if (ImGui::SliderFloat("Fly speed (m/s)", &speed, 0.6f, 150.0f, "%.0f"))
            rs_skater_set_fly_speed(speed);
        claim_page_item_focus();

        ImGui::Spacing();
        info_row("hooks", nc.step_hooked && nc.motion_hooked ? "ready" : "missing");
        info_row("armed", nc.noclip_armed ? "yes" : "no");
        snprintf(buf, sizeof(buf), "%llu", (unsigned long long)nc.step_calls);
        info_row("physics ticks", buf);
        snprintf(buf, sizeof(buf), "%llu", (unsigned long long)nc.motion_calls);
        info_row("motion ticks", buf);
        snprintf(buf, sizeof(buf), "%llu / %llu", (unsigned long long)nc.apply_ok, (unsigned long long)nc.apply_fail);
        info_row("apply ok/fail", buf);
        snprintf(buf, sizeof(buf), "%u / %u (want 9/26)", nc.last_board_parts, nc.last_rig_parts);
        info_row("board/rig parts", buf);
        snprintf(buf, sizeof(buf), "0x%llx", (unsigned long long)nc.sticky_core);
        info_row("sticky core", buf);
        info_row("status", nc.status[0] ? nc.status : "-");
        end_card();
    }
    if (tab == 2) {
        begin_card("NO BAIL", "Never wipe out");
        ImGui::PushItemFlag(ImGuiItemFlags_NoNav, true);
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(grey_text));
        ImGui::TextWrapped(
            "First step: the physics state selector never picks wipeout, the skater keeps its state. "
            "The bail animation and sound may still play. Untested on console.");
        ImGui::PopStyleColor();
        ImGui::PopItemFlag();
        bool nobail = rs_skater_no_bail() != 0;
        ImGui::BeginDisabled(!rs_skater_no_bail_ready());
        if (ImGui::Checkbox("No Bail", &nobail))
            rs_skater_set_no_bail(nobail ? 1 : 0);
        claim_page_item_focus();
        ImGui::EndDisabled();
        snprintf(buf, sizeof(buf), "%llu", rs_no_bail_filtered());
        info_row("wipeouts refused", buf);
        info_row("hook", rs_no_bail_hooked() ? "ready" : "missing");
        end_card();
    }
    if (tab == 2) {
        begin_card("BOOSTS", "Off-board velocity kick");
        ImGui::PushItemFlag(ImGuiItemFlags_NoNav, true);
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(grey_text));
        ImGui::TextWrapped("Adds speed to the skater once, only while off the board (bailed or on foot). Untested on console.");
        ImGui::PopStyleColor();
        ImGui::PopItemFlag();
        static float boost_forward = 15.0f, boost_up = 8.0f;
        ImGui::SliderFloat("Forward (m/s)", &boost_forward, 1.0f, 100.0f, "%.0f");
        claim_page_item_focus();
        ImGui::SliderFloat("Up (m/s)", &boost_up, 1.0f, 60.0f, "%.0f");
        claim_page_item_focus();
        if (ImGui::Button("Forward boost"))
            rs_skater_boost(boost_forward, 0.0f);
        claim_page_item_focus();
        ImGui::SameLine();
        if (ImGui::Button("Up boost"))
            rs_skater_boost(0.0f, boost_up);
        claim_page_item_focus();
        end_card();
    }
    if (tab == 2) {
        begin_card("DARK POP", "Catch a flip dark, press a D-pad direction in the air, land it dark");
        cfg_toggle("Dark Pop",
                   "dark_pop: catch a flip trick dark (board upside down), press D-pad Left, Down or Right in the air and "
                   "land it still dark: the game's sink-and-pop state throws the skater back up. Turn the board back over "
                   "before landing and you land normally. Needs the No Bail hook. Untested on console.",
                   "dark_pop");
        RsDarkPopStatus dp = {};
        rs_dark_pop_status(&dp);
        info_row("hook", rs_no_bail_hooked() ? "ready" : "missing");
        if (dp.board_ok)
            snprintf(buf, sizeof(buf), "%.2f", (double)dp.board_up);
        else
            snprintf(buf, sizeof(buf), "-");
        info_row("board up (in the air)", buf);
        info_row("armed", dp.armed ? "yes" : "no");
        snprintf(buf, sizeof(buf), "%llu / %llu", (unsigned long long)dp.routes, (unsigned long long)dp.pops);
        info_row("dark landings / pops", buf);
        end_card();
    }
    if (tab == 3) {
        begin_card("GAME SPEED", "Slow motion (SimulationTime.TimeScale)");
        ImGui::PushItemFlag(ImGuiItemFlags_NoNav, true);
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(grey_text));
        ImGui::TextWrapped("1.00 = the game's own speed. Applied within half a second, never in an online session. Untested on console.");
        ImGui::PopStyleColor();
        ImGui::PopItemFlag();
        float game_speed = rs_skater_game_speed();
        if (ImGui::SliderFloat("Speed", &game_speed, 0.1f, 1.0f, "%.2fx"))
            rs_skater_set_game_speed(game_speed);
        claim_page_item_focus();
        if (ImGui::Button("Normal speed"))
            rs_skater_set_game_speed(1.0f);
        claim_page_item_focus();
        RsSimTime sim = {};
        rs_skater_sim_time(&sim);
        if (sim.ready) {
            snprintf(buf, sizeof(buf), "%.3f", (double)sim.time_scale);
            info_row("TimeScale", buf);
            snprintf(buf, sizeof(buf), "%u / s", sim.sim_rate);
            info_row("sim rate", buf);
            snprintf(buf, sizeof(buf), "%.0f", (double)sim.max_sim_fps);
            info_row("max sim fps", buf);
        } else {
            info_row("settings", "not found yet");
        }
        end_card();
    }
    if (tab == 4) {
        begin_card("HALL OF MEAT", "Bails and the game's slam score");
        ImGui::PushItemFlag(ImGuiItemFlags_NoNav, true);
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(grey_text));
        ImGui::TextWrapped("Bails as the physics state selector picks them (none while No Bail is on); slam score read from the "
                           "game's score HUD. Read-only. Untested on console.");
        ImGui::PopStyleColor();
        ImGui::PopItemFlag();
        RsBailStats bails = {};
        rs_bail_stats(&bails);
        snprintf(buf, sizeof(buf), "%u%s", bails.bails, bails.in_bail ? " (bailing)" : "");
        info_row("bails", buf);
        snprintf(buf, sizeof(buf), "%.1f s / %.1f s", (double)bails.last_seconds, (double)bails.longest_seconds);
        info_row("last / longest", buf);
        snprintf(buf, sizeof(buf), "%.0f / %.0f", (double)bails.last_slam, (double)bails.best_slam);
        info_row("slam last / best", buf);
        if (ImGui::Button("Reset bails"))
            rs_bail_reset();
        claim_page_item_focus();
        ImGui::Spacing();
        RsScoreHud hud = {};
        rs_score_hud(&hud);
        if (hud.ready) {
            snprintf(buf, sizeof(buf), "%.0f x%.1f%s%s", (double)hud.line_score, (double)hud.multiplier, hud.action ? " live" : "",
                     hud.slam ? " SLAM" : "");
            info_row("line", buf);
            snprintf(buf, sizeof(buf), "%s %s", hud.header[0] ? hud.header : "-", hud.descriptor);
            info_row("sequence", buf);
            snprintf(buf, sizeof(buf), "%u / %u", hud.landed, hud.broken);
            info_row("tricks ok / broken", buf);
            snprintf(buf, sizeof(buf), "%.0f (x%.1f)", (double)hud.last_points, (double)hud.last_multiplier);
            info_row("last trick", buf);
        } else {
            info_row("score HUD", cfg_enabled("score_hud") ? "not found yet" : "off");
        }
        end_card();
    }
    if (tab == 4) {
        begin_card("TRICK FEED", "The score HUD's trick list");
        cfg_toggle("Trick feed", "Reads each trick the game writes to its trick list (newest first). Untested on console.",
                   "trick_feed");
        info_row("hook", rs_trick_feed_hooked() ? "ready" : "missing");
        RsTrickNote notes[8];
        int note_count = rs_trick_feed(notes, 8);
        for (int i = 0; i < note_count; i++) {
            const char *what = notes[i].kind == 'n' ? "trick" : notes[i].kind == 's' ? "side" : notes[i].kind == 'l' ? "landing"
                             : notes[i].kind == 'b' ? "body spin" : notes[i].kind == 'r' ? "board spin" : notes[i].kind == 'k' ? "stance"
                             : "modifier";
            info_row(what, notes[i].text);
        }
        end_card();
    }
}

static void draw_settings_page(void) {
    static const char *const k_tabs[] = {"DISPLAY", "MENU", "GAMEPLAY"};
    const int tab = category_tabs(k_tabs, 3);
    if (tab == 0) {
        begin_card("DISPLAY", "Frame rate");
        ImGui::PushItemFlag(ImGuiItemFlags_NoNav, true);
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(grey_text));
        ImGui::TextWrapped("60 fps: the display flips every vblank instead of every second one, with dynamic resolution "
                           "(16 ms GPU target, down to 50 %). The PS4 CPU holds the game near 30 (one simulation step a "
                           "frame); late frames at once lets it run a little above. Off by default.");
        ImGui::PopStyleColor();
        ImGui::PopItemFlag();
        int fps_state = fps60_state();
        bool fps60 = cfg_enabled("fps60") != 0;
        ImGui::BeginDisabled(fps_state < 0);
        if (ImGui::Checkbox("60 fps", &fps60))
            cfg_set("fps60", fps60 ? 1 : 0);
        claim_page_item_focus();
        ImGui::EndDisabled();
        bool tear = cfg_enabled("fps60_tear") != 0;
        ImGui::BeginDisabled(!fps60);
        if (ImGui::Checkbox("Show late frames at once (tearing)", &tear))
            cfg_set("fps60_tear", tear ? 1 : 0);
        claim_page_item_focus();
        ImGui::EndDisabled();
        static float s_render_scale = 1.0f;
        static bool s_scale_on;
        if (ImGui::Checkbox("Lower render scale (session)", &s_scale_on))
            fps60_set_render_scale(s_scale_on ? s_render_scale : 0);
        claim_page_item_focus();
        ImGui::BeginDisabled(!s_scale_on);
        if (ImGui::SliderFloat("Render scale", &s_render_scale, 0.5f, 1.0f, "%.2f") && s_scale_on)
            fps60_set_render_scale(s_render_scale);
        claim_page_item_focus();
        ImGui::EndDisabled();
        char scale[32];
        snprintf(scale, sizeof(scale), "%.2f", (double)fps60_render_scale());
        info_row("render scale", scale);
        info_row("applied", fps_state < 0 ? "refused (see log)" : fps_state ? "60 Hz" : "game's own");
        char rate[32];
        snprintf(rate, sizeof(rate), "%.1f", (double)overlay_flip_rate());
        info_row("frame rate", rate);
        end_card();
    }
    if (tab == 1) {
        begin_card("MENU", "Controls for this overlay");
        static float s_scale = 1.0f;
        ImGui::SliderFloat("Menu scale (session)", &s_scale, 0.75f, 1.35f, "%.2fx");
        ImGui::GetStyle().FontScaleMain = s_scale;
        claim_page_item_focus(); /* if toggle somehow skipped */
        ImGui::PushItemFlag(ImGuiItemFlags_NoNav, true);
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(grey_text));
        ImGui::TextWrapped("Scale is session-only. Circle — back to the rail.");
        ImGui::PopStyleColor();
        ImGui::PopItemFlag();
        end_card();

        /* Engine settings groups (features/boot/engine_settings.c). Off puts the game's own value back. */
    }
    if (tab == 2) {
        begin_card("GAMEPLAY", "Engine switches, as ReSkate's gameplay settings");
        cfg_toggle("Activities", "Challenges, quests and their markers in the world and on the map.", "gameplay_activities");
        cfg_toggle("Throwdown modes", "S.K.A.T.E., Spot Battle and the host's parameter panel on the throwdown picker; 1 s join countdown.",
                   "throwdown_modes");
        cfg_toggle("No idle kick", "Turns off the in-game timeouts and the inactivity kick back to the title screen.", "local_timeouts");
        cfg_toggle("Skater collision", "Players collide with each other.", "party_collision");
        cfg_toggle("Player progression", "The game's progression graphs and competitive rank.", "gameplay_progression");
        cfg_toggle("Developer menus", "Dev-only menu, content browser, legacy progression menu, new map, old Build Kit browser.",
                   "gameplay_dev_menus");
        end_card();
    }
}

static void draw_page_body(void) {
    switch (s_page) {
    case PAGE_HOME:
        draw_home_page();
        break;
    case PAGE_MAP:
        draw_map_page();
        break;
    case PAGE_BUILD:
        draw_build_page();
        break;
    case PAGE_SKATER:
        draw_skater_page();
        break;
    case PAGE_SANDBOX:
        draw_stub_page("SANDBOX", "Trainer tools (sandbox drills).");
        break;
    case PAGE_ADDONS:
        draw_stub_page("ADDONS", "Drone, Board Break, Road Rash, Hall of Meat, grind exits, music.");
        break;
    case PAGE_ONLINE:
        draw_online_page();
        break;
    case PAGE_PROGRESS:
        draw_progress_page();
        break;
    case PAGE_MODS:
        draw_stub_page("MODS", "VFS and mod list — later phase.");
        break;
    case PAGE_SETTINGS:
        draw_settings_page();
        break;
    default:
        break;
    }
}

/* Custom-drawn rail row — one highlight only, clipped to this row. */
static void rail_row(ImDrawList *dl, const char *label, bool highlighted, float width, float height) {
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ImGui::Dummy(ImVec2(width, height));

    /* Keep the highlighted row on-screen (stops a blue bar sitting under empty space). */
    if (highlighted)
        ImGui::SetScrollHereY(0.35f);

    const ImVec2 z(at.x + width, at.y + height - 2.0f);
    dl->PushClipRect(at, z, true);
    if (highlighted) {
        dl->AddRectFilled(at, z, blue);
        dl->AddRectFilled(at, ImVec2(at.x + 3.0f, z.y), white);
    }
    dl->AddText(ImGui::GetFont(), 15.0f, ImVec2(at.x + 14.0f, at.y + (height - 17.0f) * 0.5f),
                highlighted ? black : white, label);
    dl->PopClipRect();
}

static void handle_pad(void) {
    const int square = g_pad.isButtonDown(0, BUTTON_SQUARE) ? 1 : 0;

    /* Square + left stick moves the window (ReSkate-style grab). */
    if (square) {
        float lx = g_pad.getLeftStickX(0);
        float ly = g_pad.getLeftStickY(0);
        if (lx > -0.15f && lx < 0.15f)
            lx = 0.0f;
        if (ly > -0.15f && ly < 0.15f)
            ly = 0.0f;
        if (lx != 0.0f || ly != 0.0f) {
            ImVec2 p = ImGui::GetWindowPos();
            const float spd = 14.0f;
            ImGui::SetWindowPos(ImVec2(p.x + lx * spd, p.y + ly * spd));
        }
    }

    const int up = g_pad.isButtonDown(0, BUTTON_UP) ? 1 : 0;
    const int down = g_pad.isButtonDown(0, BUTTON_DOWN) ? 1 : 0;
    const int cross = g_pad.isButtonDown(0, BUTTON_CROSS) ? 1 : 0;
    const int circle = g_pad.isButtonDown(0, BUTTON_CIRCLE) ? 1 : 0;
    const int l1 = g_pad.isButtonDown(0, BUTTON_L1) ? 1 : 0;
    const int r1 = g_pad.isButtonDown(0, BUTTON_R1) ? 1 : 0;
    const int both = (l1 && r1) ? 1 : 0;

    if (!s_shoulders_armed) {
        if (!l1 && !r1)
            s_shoulders_armed = 1;
    }

    if (s_focus == FOCUS_RAIL) {
        if (edge(up, &s_up_held))
            s_cursor = (s_cursor + PAGE_COUNT - 1) % PAGE_COUNT;
        if (edge(down, &s_down_held))
            s_cursor = (s_cursor + 1) % PAGE_COUNT;

        if (s_shoulders_armed && !both && !square) {
            if (edge(l1, &s_l1_held))
                s_cursor = (s_cursor + PAGE_COUNT - 1) % PAGE_COUNT;
            if (edge(r1, &s_r1_held))
                s_cursor = (s_cursor + 1) % PAGE_COUNT;
        } else {
            s_l1_held = l1;
            s_r1_held = r1;
        }

        if (edge(cross, &s_cross_held) && !square) {
            s_page = s_cursor;
            s_focus = FOCUS_PAGE;
            s_page_focus_pending = 1;
            s_page_nav_gate = 1; /* don't Activate until Cross is released */
        }
        if (edge(circle, &s_circle_held) && !square)
            s_want_close = 1;
    } else {
        s_up_held = up;
        s_down_held = down;
        s_l1_held = l1;
        s_r1_held = r1;
        s_cross_held = cross;
        if (s_page_nav_gate && !cross)
            s_page_nav_gate = 0;
        if (edge(circle, &s_circle_held) && !square) {
            s_focus = FOCUS_RAIL;
            s_cursor = s_page;
            s_page_focus_pending = 0;
            s_page_nav_gate = 0;
        }
    }
}

extern "C" void debug_ui_menu_draw(int just_opened) {
    s_want_close = 0;
    if (just_opened) {
        s_page = PAGE_HOME;
        s_cursor = PAGE_HOME;
        s_focus = FOCUS_RAIL;
        s_shoulders_armed = 0;
        s_page_focus_pending = 0;
        s_page_nav_gate = 0;
        s_l1_held = s_r1_held = 1;
        s_up_held = s_down_held = s_cross_held = s_circle_held = 0;
    }

    ImGuiIO &io = ImGui::GetIO();
    const int square = g_pad.isButtonDown(0, BUTTON_SQUARE) ? 1 : 0;

    const float max_w = io.DisplaySize.x > 48.0f ? io.DisplaySize.x - 40.0f : 900.0f;
    const float max_h = io.DisplaySize.y > 48.0f ? io.DisplaySize.y - 40.0f : 640.0f;
    const float want_w = max_w < 1080.0f ? max_w : 1080.0f;
    const float want_h = max_h < 720.0f ? max_h : 720.0f;
    ImGui::SetNextWindowSize(ImVec2(want_w, want_h), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSizeConstraints(ImVec2(720.0f < max_w ? 720.0f : max_w, 520.0f < max_h ? 520.0f : max_h),
                                        ImVec2(max_w, max_h));
    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f), ImGuiCond_FirstUseEver,
                            ImVec2(0.5f, 0.5f));
    if (just_opened)
        ImGui::SetNextWindowFocus();

    /* NoNav on the shell — page child owns gamepad focus after Cross. */
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoCollapse |
                                   ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoNav;
    if (!ImGui::Begin("OrbiSkate###orbiskate-menu", nullptr, flags)) {
        ImGui::End();
        return;
    }

    handle_pad();

    /* After pad: enable ImGui gamepad for the next NewFrame once Cross is released. */
    if (page_nav_allowed() && !s_page_nav_gate)
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad;
    else
        io.ConfigFlags &= ~ImGuiConfigFlags_NavEnableGamepad;

    /* Square-move / rail: never treat Cross as a mouse click. R2 clicks when mouse is on. */
    if (s_focus == FOCUS_RAIL || square)
        io.MouseDown[0] = false;
    io.MouseDown[1] = false;

    const ImVec2 size = ImGui::GetWindowSize();
    ImDrawList *draw = ImGui::GetWindowDrawList();
    const float sidebar = 188.0f;

    /* Keep on-screen after Square move / mouse drag. */
    {
        ImVec2 p = ImGui::GetWindowPos();
        const float bx = p.x < 0.0f ? 0.0f : (p.x > io.DisplaySize.x - size.x ? io.DisplaySize.x - size.x : p.x);
        const float by = p.y < 0.0f ? 0.0f : (p.y > io.DisplaySize.y - size.y ? io.DisplaySize.y - size.y : p.y);
        if (bx != p.x || by != p.y)
            ImGui::SetWindowPos(ImVec2(bx, by));
    }

    const ImVec2 o = ImGui::GetWindowPos();
    draw->AddRectFilled(o, ImVec2(o.x + sidebar, o.y + size.y), sidebar_bg);
    draw->AddRectFilled(ImVec2(o.x + sidebar - 1.0f, o.y), ImVec2(o.x + sidebar, o.y + size.y),
                        IM_COL32(40, 41, 44, 255));
    draw_wordmark(draw, ImVec2(o.x + 14.0f, o.y + 14.0f));
    draw->AddText(ImGui::GetFont(), 10.0f, ImVec2(o.x + 14.0f, o.y + 50.0f), grey_text, "YOUR SESSION. YOUR RULES.");

    ImGui::SetCursorPos(ImVec2(8.0f, 72.0f));
    const float rail_h = size.y - 114.0f;
    ImGui::BeginChild("navigation", ImVec2(sidebar - 16.0f, rail_h > 80.0f ? rail_h : 80.0f), ImGuiChildFlags_None,
                      ImGuiWindowFlags_NoNav);
    ImDrawList *rail_dl = ImGui::GetWindowDrawList();
    const float rail = sidebar - 16.0f;
    const float row_h = 26.0f;

    /* Only one blue highlight: rail cursor, or the open page while inside it. */
    const int hi = (s_focus == FOCUS_RAIL) ? s_cursor : s_page;

    for (int i = 0; i < PAGE_COUNT; ++i) {
        if (const char *group = group_of(i)) {
            ImGui::Dummy(ImVec2(0.0f, 6.0f));
            const ImVec2 gat = ImGui::GetCursorScreenPos();
            rail_dl->AddText(ImGui::GetFont(), 10.0f, ImVec2(gat.x + 10.0f, gat.y), IM_COL32(100, 102, 108, 255), group);
            ImGui::Dummy(ImVec2(rail, 14.0f));
        }
        ImGui::PushID(i);
        rail_row(rail_dl, k_page_names[i], hi == i, rail, row_h);
        ImGui::PopID();
    }
    ImGui::EndChild();

    {
        const float py = o.y + size.y - 34.0f;
        const char *hint = s_focus == FOCUS_RAIL ? "Close" : "Back";
        draw->AddRectFilled(ImVec2(o.x + 12.0f, py), ImVec2(o.x + 38.0f, py + 20.0f), white, 2.0f);
        draw->AddText(ImGui::GetFont(), 12.0f, ImVec2(o.x + 20.0f, py + 3.0f), black, "O");
        draw->AddText(ImGui::GetFont(), 12.0f, ImVec2(o.x + 46.0f, py + 3.0f), white, hint);
    }

    draw_page_title(draw, ImVec2(o.x + sidebar + 22.0f, o.y + 12.0f), k_page_names[s_page], k_page_subtitles[s_page]);

    ImGui::SetCursorPos(ImVec2(size.x - 44.0f, 14.0f));
    ImGui::PushStyleColor(ImGuiCol_Button, ImGui::ColorConvertU32ToFloat4(tile_grey));
    ImGui::PushItemFlag(ImGuiItemFlags_NoNav, true);
    if (ImGui::Button("X##close", ImVec2(28.0f, 28.0f)))
        s_want_close = 1;
    ImGui::PopItemFlag();
    ImGui::PopStyleColor();

    /* Dim page body while picking from the rail. */
    const float page_alpha = s_focus == FOCUS_RAIL ? 0.55f : 1.0f;
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, page_alpha);
    ImGui::SetCursorPos(ImVec2(sidebar + 18.0f, 66.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8.0f, 4.0f));
    /* Own nav window (not flattened into NoNav parent) so D-pad reaches widgets. */
    ImGui::BeginChild("page", ImVec2(size.x - sidebar - 32.0f, size.y - 84.0f),
                      ImGuiChildFlags_AlwaysUseWindowPadding,
                      page_nav_allowed() ? ImGuiWindowFlags_None : ImGuiWindowFlags_NoNav);
    if (s_page_focus_pending && page_nav_allowed())
        ImGui::SetWindowFocus();
    /* Right stick scrolls the page body (left stick is ImGui nav / noclip steer). */
    if (page_nav_allowed() && !square) {
        float ry = g_pad.getRightStickY(0);
        if (ry > 0.18f || ry < -0.18f)
            ImGui::SetScrollY(ImGui::GetScrollY() + ry * 48.0f);
    }
    draw_page_body();
    if (s_page_focus_pending)
        s_page_focus_pending = 0; /* stubs / empty pages */
    ImGui::EndChild();
    ImGui::PopStyleVar(2);

    ImGui::End();
}

/* Pause Multiplayer / Mod Options use native Page_Widget in hub.c — not ImGui. */
void debug_ui_pause_pages_draw(void) {}
