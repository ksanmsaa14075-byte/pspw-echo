// SPDX-License-Identifier: GPL-3.0-or-later
#include "downloads.h"
#include "gfx.h"
#include "mod_manager.h"
#include "net.h"
#include <algorithm>
#include <atomic>
#include <memory>
#include <new>
#include <mutex>
#include <orbis/Pad.h>
#include <thread>

namespace downloads {
namespace {
using ui::S;

enum Stage { QUEUED, WORKING, DONE, FAILED, CANCELLED };

struct Job {
    mods::Package pkg;
    std::shared_ptr<const std::vector<mods::Package>> listing;
    bool update = false;
    std::atomic<int> state{QUEUED};
    std::atomic<float> frac{0};
    Cancel cancel{false};
    std::string msg, error; // guarded by g_m
    bool collected = false; // UI thread
};

std::mutex g_m;
std::vector<std::shared_ptr<Job>> g_jobs; // guarded by g_m
bool g_worker = false;                    // guarded by g_m: the install thread is running
// UI thread
std::string g_summary;
int g_done = 0, g_failed = 0, g_cancelled = 0;
std::string g_last;
bool g_open = false;
int g_sel = 0, g_first = 0;

bool over(int s) { return s >= DONE; }

// The install thread: the next mod waiting until none is, then ends. One at a time: each install rewrites mods.json
// and the load order. ponytail: no parallel downloads (upstream's parallel_downloads); split download from install
// if big mod packs make the wait long.
void work() {
    for (;;) {
        std::shared_ptr<Job> j;
        {
            std::lock_guard<std::mutex> l(g_m);
            for (auto &x : g_jobs)
                if (x->state == QUEUED) {
                    if (x->cancel) {
                        x->state = CANCELLED;
                        continue;
                    }
                    j = x;
                    break;
                }
            if (!j) {
                g_worker = false;
                return;
            }
            j->state = WORKING;
        }
        Progress p = [&j](const std::string &m, float f) {
            std::lock_guard<std::mutex> l(g_m);
            j->msg = m;
            if (f >= 0)
                j->frac = 0.9f * std::min(1.0f, f); // the rest is unpacking it
            else if (m.compare(0, 10, "Extracting") == 0)
                j->frac = 0.9f;
        };
        std::string err;
        bool ok = false;
        try { // an allocation that fails here must fail this mod, not kill the launcher
            ok = mod_manager::install(j->pkg, *j->listing, p, j->cancel, err);
        } catch (const std::bad_alloc &) {
            err = "Not enough memory to install this mod.";
        }
        std::lock_guard<std::mutex> l(g_m);
        j->error = err;
        j->frac = 1;
        j->state = ok ? DONE : j->cancel ? CANCELLED : FAILED;
    }
}

std::string status(const Job &j, int s, const std::string &msg, const std::string &error) {
    switch (s) {
    case QUEUED: return j.cancel ? "Cancelling" : "Waiting";
    case WORKING: return j.cancel ? "Cancelling" : msg.empty() ? "Downloading" : msg;
    case DONE: return j.update ? "Updated" : "Installed";
    case FAILED: return error.empty() ? "Failed" : "Failed: " + error;
    default: return "Cancelled";
    }
}

struct Row {
    std::shared_ptr<Job> job;
    int state;
    std::string msg, error;
};

std::vector<Row> rows() {
    std::vector<Row> out;
    std::lock_guard<std::mutex> l(g_m);
    for (auto &j : g_jobs)
        out.push_back({j, j->state.load(), j->msg, j->error});
    return out;
}

void clear() {
    std::lock_guard<std::mutex> l(g_m);
    g_jobs.erase(std::remove_if(g_jobs.begin(), g_jobs.end(), [](const std::shared_ptr<Job> &j) { return over(j->state) && j->collected; }),
                 g_jobs.end());
    if (g_jobs.empty())
        g_open = false;
}

void cancel_all() {
    std::lock_guard<std::mutex> l(g_m);
    for (auto &j : g_jobs)
        if (!over(j->state))
            j->cancel = true;
}
} // namespace

std::string add(const std::vector<mods::Package> &pkgs, const std::vector<mods::Package> &listing) {
    if (pkgs.empty())
        return "";
    std::string err;
    if (!net::init(err))
        return err;
    auto copy = std::make_shared<const std::vector<mods::Package>>(listing);
    auto have = mods::installed();
    std::lock_guard<std::mutex> l(g_m);
    if (std::all_of(g_jobs.begin(), g_jobs.end(), [](const std::shared_ptr<Job> &j) { return over(j->state); }))
        g_jobs.clear(); // a new lot: the bar starts again
    for (auto &p : pkgs) {
        if (std::any_of(g_jobs.begin(), g_jobs.end(), [&](const std::shared_ptr<Job> &j) { return j->pkg.full_name == p.full_name; }))
            continue;
        auto j = std::make_shared<Job>();
        j->pkg = p;
        j->listing = copy;
        j->update = std::any_of(have.begin(), have.end(), [&](const mods::Installed &i) { return i.folder == p.full_name; });
        g_jobs.push_back(j);
    }
    if (!g_worker) {
        g_worker = true;
        std::thread(work).detach();
    }
    return "";
}

bool busy() {
    std::lock_guard<std::mutex> l(g_m);
    return std::any_of(g_jobs.begin(), g_jobs.end(), [](const std::shared_ptr<Job> &j) { return !over(j->state); });
}

std::string label(const std::string &full_name) {
    std::lock_guard<std::mutex> l(g_m);
    for (auto &j : g_jobs)
        if (j->pkg.full_name == full_name) {
            if (j->state == QUEUED)
                return "QUEUED";
            if (j->state == WORKING)
                return "INSTALLING";
        }
    return "";
}

bool collect() {
    bool arrived = false, idle = true, any = false;
    {
        std::lock_guard<std::mutex> l(g_m);
        for (auto &j : g_jobs) {
            const int s = j->state;
            if (!over(s)) {
                idle = false;
                continue;
            }
            if (j->collected)
                continue;
            j->collected = true;
            any = true;
            if (s == DONE) {
                arrived = true;
                g_done++;
                g_last = (j->update ? "Updated " : "Installed ") + j->pkg.title + " v" + j->pkg.version;
            } else if (s == FAILED)
                g_failed++;
            else
                g_cancelled++;
        }
    }
    if (any && idle) { // what the lot came to
        g_summary = g_done == 0 ? (g_cancelled ? "Install cancelled. The mods folder is as it was." : "Nothing was installed.")
                    : g_done == 1 ? g_last + ". It loads the next time skate. starts."
                                  : "Installed or updated " + std::to_string(g_done) + " mods. Changes apply the next time skate. starts.";
        if (g_failed)
            g_summary = std::to_string(g_failed) + " of " + std::to_string(g_done + g_failed + g_cancelled) +
                        " could not be installed. L3 shows why.";
        g_done = g_failed = g_cancelled = 0;
    }
    return arrived;
}

int bar_height() {
    std::lock_guard<std::mutex> l(g_m);
    return g_jobs.empty() ? 0 : S(46) + S(10);
}

bool open() { return g_open; }

void draw(const ui::Page &p) {
    std::vector<Row> rs = rows();
    if (rs.empty())
        return;
    gfx::Font &bf = gfx::bold_font(), &sf = gfx::small_font();
    int waiting = 0, active = 0, finished = 0, failed = 0;
    float progress = 0;
    std::string names;
    for (auto &r : rs) {
        if (r.state == QUEUED)
            waiting++;
        else if (!over(r.state)) {
            active++;
            names += (names.empty() ? "" : ", ") + r.job->pkg.title;
        } else {
            finished++;
            failed += r.state == FAILED;
        }
        progress += over(r.state) ? 1.0f : std::clamp(r.job->frac.load(), 0.0f, 1.0f);
    }
    progress /= (float)rs.size();
    const bool working = waiting || active;

    // the bar (downloads_bar), under the page's foot line
    const int x = p.edge, w = p.right - p.edge, h = S(46), y = p.foot_y + S(34) + S(10);
    const Color bg = {26, 28, 34};
    gfx::round_rect(x, y, w, h, S(6), bg);
    gfx::round_outline(x, y, w, h, S(6), working ? ui::BLUE : ui::LINE, working ? 255 : ui::LINE_A, working ? 2 : 1);
    const int ty = y + (h - bf.size) / 2, right = x + w - S(16);
    const std::string q = g_open ? "L3  HIDE QUEUE" : "L3  VIEW QUEUE";
    const int qw = ui::hint_width(sf, q);
    ui::hint_text(sf, right - qw, y + (h + gfx::ascent(sf)) / 2 - 2, q, ui::MUTED, bg);
    int tx = x + S(16);
    if (working) {
        const std::string head = "DOWNLOADING  " + std::to_string(std::min(finished + 1, (int)rs.size())) + " of " + std::to_string(rs.size());
        gfx::text_top(bf, tx, ty, head, ui::TEXT);
        tx += gfx::text_width(bf, head) + S(16);
        const std::string pc = std::to_string((int)(progress * 100 + 0.5f)) + "%";
        const int pw = gfx::text_width(bf, pc), bar_end = right - qw - S(20) - pw - S(12);
        const int bar_start = std::min(bar_end - S(120), std::max(tx, x + (int)(w * 0.42f)));
        gfx::text_top(sf, tx, y + (h - sf.size) / 2, names, ui::MUTED, bar_start - S(14) - tx);
        gfx::round_rect(bar_start, y + h / 2 - S(6), bar_end - bar_start, S(12), S(6), {255, 255, 255}, 20);
        const int fw = (int)((bar_end - bar_start) * progress);
        if (fw > 0)
            gfx::round_rect(bar_start, y + h / 2 - S(6), std::max(fw, S(12)), S(12), S(6), ui::BLUE);
        gfx::text_top(bf, bar_end + S(12), ty, pc, ui::TEXT);
    } else {
        gfx::circle(tx + S(6), y + h / 2.0f, S(5), failed ? ui::DANGER : ui::GOOD);
        gfx::text_top(sf, tx + S(20), y + (h - sf.size) / 2, g_summary, ui::TEXT, right - qw - S(24) - tx - S(20));
    }
    if (!g_open)
        return;

    // the queue, over the page above the bar (downloads_queue)
    const int rh = S(58), shown = std::min((int)rs.size(), 7);
    const int qw2 = std::min(w, S(620)), qh = shown * rh + S(58), qx = x + w - qw2, qy = y - qh - S(8);
    const Color qbg = {20, 22, 27};
    gfx::round_rect(qx, qy, qw2, qh, S(6), qbg);
    gfx::round_outline(qx, qy, qw2, qh, S(6), ui::LINE, ui::LINE_A);
    const int cx = qx + S(16), cw = qw2 - S(32);
    gfx::text_top(bf, cx, qy + S(12), "DOWNLOADS", ui::TEXT);
    gfx::text_top(sf, cx + gfx::text_width(bf, "DOWNLOADS") + S(10), qy + S(12) + (bf.size - sf.size) / 2,
                  working ? "one at a time" : "done", ui::MUTED);
    const std::string all = working ? "SQUARE  Cancel all" : "SQUARE  Clear";
    const int aw = ui::hint_width(sf, all) + S(24);
    ui::button(qx + qw2 - S(16) - aw, qy + S(8), aw, S(30), all, ui::PLAIN);
    g_sel = std::max(0, std::min(g_sel, (int)rs.size() - 1));
    if (g_sel < g_first)
        g_first = g_sel;
    if (g_sel >= g_first + shown)
        g_first = g_sel - shown + 1;
    const int ry0 = qy + S(46);
    for (int i = 0; i < shown && g_first + i < (int)rs.size(); i++) {
        const Row &r = rs[g_first + i];
        const Job &j = *r.job;
        const int ry = ry0 + i * rh;
        const bool done = over(r.state), sel = g_first + i == g_sel;
        if (sel)
            gfx::round_rect(qx + S(6), ry, qw2 - S(12), rh, S(4), {38, 42, 50});
        const Color shade = r.state == FAILED ? ui::DANGER : r.state == DONE ? ui::GOOD : ui::MUTED;
        gfx::text_top(bf, cx, ry + S(4), j.pkg.title + "  v" + j.pkg.version, done && r.state != DONE ? ui::MUTED : ui::TEXT, cw - S(44));
        gfx::text_top(sf, cx, ry + S(4) + bf.size + S(2), status(j, r.state, r.msg, r.error), shade, cw - S(44));
        if (!done) {
            const int bw = cw - S(44), by = ry + rh - S(7);
            gfx::fill(cx, by, bw, S(4), {255, 255, 255}, 20);
            const int fw = (int)(bw * std::clamp(j.frac.load(), 0.0f, 1.0f));
            if (fw > 0)
                gfx::fill(cx, by, fw, S(4), ui::BLUE, 255);
        }
    }
    ui::scrollbar(qx + qw2 - S(10), ry0, shown * rh, g_first, shown, (int)rs.size());
}

void on_button(unsigned b) {
    if (b & ORBIS_PAD_BUTTON_L3) {
        g_open = !g_open && bar_height() > 0;
        return;
    }
    if (!g_open)
        return;
    std::vector<Row> rs = rows();
    if (b & ORBIS_PAD_BUTTON_UP)
        g_sel--;
    if (b & ORBIS_PAD_BUTTON_DOWN)
        g_sel++;
    g_sel = std::max(0, std::min(g_sel, (int)rs.size() - 1));
    if ((b & ORBIS_PAD_BUTTON_CROSS) && g_sel < (int)rs.size()) {
        const Row &r = rs[g_sel];
        if (!over(r.state))
            r.job->cancel = true;
        else if (r.job->collected) {
            std::lock_guard<std::mutex> l(g_m);
            g_jobs.erase(std::remove(g_jobs.begin(), g_jobs.end(), r.job), g_jobs.end());
            if (g_jobs.empty())
                g_open = false;
        }
    }
    if (b & ORBIS_PAD_BUTTON_SQUARE) {
        if (busy())
            cancel_all();
        else
            clear();
    }
    if (b & ORBIS_PAD_BUTTON_CIRCLE)
        g_open = false;
}

std::string hint() {
    std::vector<Row> rs = rows();
    const bool done = g_sel < (int)rs.size() && over(rs[g_sel].state);
    return std::string("UP/DOWN  Move      CROSS  ") + (done ? "Take off the list" : "Cancel this one") +
           (busy() ? "      SQUARE  Cancel all" : "      SQUARE  Clear") + "      L3  Hide      CIRCLE  Close";
}
} // namespace downloads
