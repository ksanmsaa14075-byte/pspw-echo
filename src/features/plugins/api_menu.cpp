// SPDX-License-Identifier: GPL-3.0-or-later
// reskate.menu.page (plugin_api_ui.cpp page and its widgets): a plugin's own page, shown in the menu's MODS > PLUGINS
// tab. While the menu shows a page, menu_tick (game thread) runs its function each client tick with the `ui` table; the
// widgets it made are copied out for the menu (overlay thread), and what the player switched or pressed there comes
// back to the next run, as ReSkate's build_panels and its actions.
#include "features/plugins/host.h"
#include "features/plugins/plugins.h"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <mutex>

namespace plug {
namespace {
std::mutex g_lock; // the menu's side: below, the published page, the actions and the page it shows
RsPageWidget g_published[RS_PAGE_WIDGETS];
int g_published_count = -1, g_published_plugin = -1;
struct Act {
    char id[33];
    int on;
};
Act g_acts[8];
int g_act_count;
int g_shown = -1;     // index in the plugins' list of the page the menu shows
double g_shown_at;    // when the menu last drew it: the page stops being built half a second after
struct PageTitle {
    int plugin;
    char title[32];
};
PageTitle g_titles[16];
int g_title_count;

// Game thread only: the page being built and what came from the menu for it.
Plugin *g_building;
RsPageWidget g_build[RS_PAGE_WIDGETS];
int g_build_count;
Act g_pending[8];
int g_pending_count;

void copy(char *out, std::size_t size, const std::string &text) { std::snprintf(out, size, "%s", text.c_str()); }

std::string checked(lua_State *L, int index, std::size_t most, const char *what) {
    std::size_t length = 0;
    const char *text = luaL_checklstring(L, index, &length);
    if (length > most) luaL_error(L, "%s is at most %d characters", what, static_cast<int>(most));
    return {text, length};
}

RsPageWidget &widget(lua_State *L, int kind) {
    if (!g_building || g_building != &plugin_of(L)) luaL_error(L, "widgets are only made inside a page's function");
    if (g_build_count >= RS_PAGE_WIDGETS) luaL_error(L, "a page has at most %d widgets on OrbiSkate", RS_PAGE_WIDGETS);
    auto &w = g_build[g_build_count++];
    w = {};
    w.kind = kind;
    return w;
}

const Act *pending(const char *id) {
    for (int i = 0; i < g_pending_count; ++i)
        if (!std::strcmp(g_pending[i].id, id)) return &g_pending[i];
    return nullptr;
}

int with_text(lua_State *L, int kind) {
    auto &w = widget(L, kind);
    if (kind != RS_PW_SEPARATOR) copy(w.text, sizeof(w.text), checked(L, 2, 300, "a widget's text"));
    return 0;
}
int ui_heading(lua_State *L) { return with_text(L, RS_PW_HEADING); }
int ui_label(lua_State *L) { return with_text(L, RS_PW_LABEL); }
int ui_separator(lua_State *L) { return with_text(L, RS_PW_SEPARATOR); }
int ui_note(lua_State *L) { return with_text(L, RS_PW_NOTE); }
int ui_warn(lua_State *L) { return with_text(L, RS_PW_WARN); }

// card(title, subtitle), info(label, value): a title or label and a second, optional or not, text.
int ui_card(lua_State *L) {
    auto &w = widget(L, RS_PW_CARD);
    copy(w.text, sizeof(w.text), checked(L, 2, 60, "a card's title"));
    if (!lua_isnoneornil(L, 3)) copy(w.help, sizeof(w.help), checked(L, 3, 120, "a card's subtitle"));
    return 0;
}
int ui_info(lua_State *L) {
    auto &w = widget(L, RS_PW_INFO);
    copy(w.text, sizeof(w.text), checked(L, 2, 60, "an info line's label"));
    copy(w.help, sizeof(w.help), checked(L, 3, 200, "an info line's value"));
    return 0;
}

// toggle(id, text, on, help): what the player made it since the last run, else `on`. button(id, text): pressed.
int ui_toggle(lua_State *L) {
    auto &w = widget(L, RS_PW_TOGGLE);
    copy(w.id, sizeof(w.id), checked(L, 2, 32, "a widget's id"));
    copy(w.text, sizeof(w.text), checked(L, 3, 60, "a toggle's text"));
    w.on = lua_toboolean(L, 4);
    if (!lua_isnoneornil(L, 5)) copy(w.help, sizeof(w.help), checked(L, 5, 300, "a toggle's help"));
    if (const auto *act = pending(w.id)) w.on = act->on;
    lua_pushboolean(L, w.on);
    return 1;
}
int ui_button(lua_State *L) {
    auto &w = widget(L, RS_PW_BUTTON);
    copy(w.id, sizeof(w.id), checked(L, 2, 32, "a widget's id"));
    copy(w.text, sizeof(w.text), checked(L, 3, 60, "a button's text"));
    lua_pushboolean(L, pending(w.id) != nullptr);
    return 1;
}

// ponytail: the other widgets show nothing and give back the value they were given (the player cannot change it);
// draw them in menu.cpp, as toggle, when a plugin needs one.
int ui_unshown(lua_State *L) {
    const char *name = lua_tostring(L, lua_upvalueindex(1));
    const int value = static_cast<int>(lua_tointeger(L, lua_upvalueindex(2)));
    auto &p = plugin_of(L);
    if (p.told.insert(name).second) say(p, "warn: ", std::string(name) + " is not shown on OrbiSkate (PS4) yet");
    if (!value) return 0;
    if (lua_isnoneornil(L, value)) {
        if (!std::strcmp(name, "ui:section")) lua_pushboolean(L, 1);
        else if (!std::strcmp(name, "ui:tabs") || !std::strcmp(name, "ui:dropdown")) lua_pushinteger(L, 1);
        else lua_pushnil(L);
    } else lua_pushvalue(L, value);
    return 1;
}

// reskate.menu.page(title, build): one a plugin.
int api_menu_page(lua_State *L) {
    auto &p = plugin_of(L);
    need(L, p, "menu", "reskate.menu.page");
    const auto title = checked(L, 1, 24, "a page's title");
    luaL_checktype(L, 2, LUA_TFUNCTION);
    if (title.empty()) luaL_argerror(L, 1, "a page needs a title");
    if (p.page) luaL_error(L, "a plugin has one page");
    lua_pushvalue(L, 2);
    p.page = lua_ref(L, -1);
    lua_pop(L, 1);
    p.page_title = title;
    return 0;
}
} // namespace

void install_menu(Plugin &p, lua_State *L) {
    add_functions(L, "menu", {{"page", api_menu_page}});
    lua_newtable(L);
    const std::pair<const char *, lua_CFunction> shown[] = {{"heading", ui_heading}, {"label", ui_label}, {"separator", ui_separator},
        {"note", ui_note}, {"warn", ui_warn}, {"card", ui_card}, {"info", ui_info}, {"toggle", ui_toggle}, {"button", ui_button}};
    for (const auto &[name, function] : shown) {
        lua_pushcfunction(L, function, name);
        lua_setfield(L, -2, name);
    }
    // Each with the argument its value is in (plugin_api_ui.cpp), 0 for none.
    const std::pair<const char *, int> unshown[] = {{"buttons", 0}, {"bar", 0}, {"slider", 4}, {"stepper", 4}, {"text", 4},
        {"colour", 4}, {"color", 4}, {"tabs", 4}, {"dropdown", 5}, {"list", 5}, {"section", 5}};
    for (const auto &[name, value] : unshown) {
        const auto full = std::string("ui:") + name;
        lua_pushstring(L, full.c_str());
        lua_pushinteger(L, value);
        lua_pushcclosure(L, ui_unshown, full.c_str(), 2);
        lua_setfield(L, -2, name);
    }
    p.ui = lua_ref(L, -1);
    lua_pop(L, 1);
}

// From game_tick: the list of pages for the menu, and the shown page run while the menu draws it.
void menu_tick(const std::vector<std::unique_ptr<Plugin>> &plugins) {
    PageTitle titles[16];
    int count = 0;
    for (std::size_t i = 0; i < plugins.size() && count < 16; ++i)
        if (plugins[i]->running && plugins[i]->page && plugins[i]->permissions.contains("menu")) {
            titles[count].plugin = static_cast<int>(i);
            copy(titles[count].title, sizeof(titles[count].title), plugins[i]->page_title);
            ++count;
        }
    int shown;
    {
        std::lock_guard guard{g_lock};
        std::memcpy(g_titles, titles, sizeof(titles[0]) * count);
        g_title_count = count;
        shown = now_ms() - g_shown_at < 500 ? g_shown : -1;
        std::memcpy(g_pending, g_acts, sizeof(g_acts[0]) * g_act_count);
        g_pending_count = g_act_count;
        g_act_count = 0;
    }
    if (shown < 0 || shown >= static_cast<int>(plugins.size())) return;
    auto &p = *plugins[shown];
    if (!p.running || !p.page || !p.L) return;
    g_building = &p;
    g_build_count = 0;
    lua_getref(p.L, p.page);
    lua_getref(p.L, p.ui);
    call(p, 1, "the page " + p.page_title);
    g_building = nullptr;
    std::lock_guard guard{g_lock};
    std::memcpy(g_published, g_build, sizeof(g_build[0]) * g_build_count);
    g_published_count = g_build_count;
    g_published_plugin = shown;
}
} // namespace plug

extern "C" int plugins_pages(int *plugin, char (*titles)[32], int most) {
    using namespace plug;
    std::lock_guard guard{g_lock};
    const int count = std::min(most, g_title_count);
    for (int i = 0; i < count; ++i) {
        plugin[i] = g_titles[i].plugin;
        std::memcpy(titles[i], g_titles[i].title, 32);
    }
    return count;
}

extern "C" int plugins_page(int plugin, RsPageWidget *out, int most) {
    using namespace plug;
    std::lock_guard guard{g_lock};
    g_shown = plugin;
    g_shown_at = now_ms();
    if (g_published_plugin != plugin) return -1;
    const int count = std::min(most, g_published_count);
    std::memcpy(out, g_published, sizeof(out[0]) * count);
    return count;
}

extern "C" void plugins_page_act(const char *id, int on) {
    using namespace plug;
    std::lock_guard guard{g_lock};
    if (g_act_count >= 8) return;
    std::snprintf(g_acts[g_act_count].id, sizeof(g_acts[0].id), "%s", id);
    g_acts[g_act_count++].on = on;
}
