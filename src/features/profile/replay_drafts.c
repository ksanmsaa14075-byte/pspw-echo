// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"

// replay_drafts=1: ReSkate Extension/Settings/replay_drafts.cpp. The replay editor lists drafts from the game's media
// catalogue, which the game makes for the user signed in to its backend: with no backend there is none, and a saved
// draft is never listed. Once in a level, the catalogue container's own sign-in answer is called with a local user,
// then the catalogue's first load is marked done if its posted task never ran (notes/re/profile_replay_drafts.md).
// Left out: ReSkate's removal of earlier sessions' thumbnails (the folder on the console is not known yet).

#if defined(ADDR_MEDIA_CATALOG_CONTAINER_VTABLE)
#define RS_CONTAINER_LISTENER 0x60
#define RS_CONTAINER_CATALOGUE 0x68
#define RS_CATALOGUE_FOLDER 0x0
#define RS_CATALOGUE_MANAGER 0x30
#define RS_CATALOGUE_ENTRIES 0x38
#define RS_CATALOGUE_ENTRY_SIZE 0x130
#define RS_CATALOGUE_NEXT_ID 0x58
#define RS_CATALOGUE_READY 0x5c
#define RS_MANAGER_FOLDER 0x38
#define RS_SIGN_IN_DELAY_MS 10000 // in a level this long: the game had its chance to sign a user in itself
#define RS_READY_WAIT_MS 5000
#define RS_PATH_MAX 256

typedef uint64_t (*lookup_fn)(uint64_t services);
typedef void (*user_added_fn)(uint64_t container, void *user);
typedef uint64_t (*vfs_mkdir_fn)(uint64_t vfs, const char *path);

// The game's own mkdir, observed: the save job builds "<folder>/<id>" and hands it here, so the log line names the
// exact path the save tried and what the VFS answered (nonzero = made, 0 = failed and the save is dropped silently).
static Detour g_mkdir_detour;
static volatile int g_mkdir_installed, g_mkdir_lines;
static uint64_t vfs_mkdir_logged(uint64_t vfs, const char *path) {
    uint64_t (*original)(uint64_t, const char *) = (uint64_t (*)(uint64_t, const char *))g_mkdir_detour.StubPtr;
    uint64_t singleton = stall_u64(g_base + ADDR_MEDIA_CATALOG_VFS);
    int ours = vfs && vfs == singleton && path && readable((uintptr_t)path, 1, NULL, NULL);
    char text[RS_PATH_MAX];
    if (ours)
        read_cstr((uintptr_t)path, text, sizeof(text));
    uint64_t made = original(vfs, path);
    if (ours && g_mkdir_lines < 64) {
        g_mkdir_lines++;
        rs_log("OrbiSkate: replay_drafts: vfs mkdir '%s' -> 0x%lx%s from 0x%lx", text, (unsigned long)(made & 0xff),
               (made & 0xff) ? "" : " FAILED", (unsigned long)(uintptr_t)__builtin_return_address(0));
    }
    return made;
}

// What a signed-in user is to the catalogue: an engine string id at +0x18 (nothing else is read).
typedef struct {
    uint8_t head[0x18];
    char id[16];
    uint8_t tail[0x18];
} LocalUser;

static uint64_t container_of(lookup_fn lookup) {
    uint64_t services = stall_u64(g_base + ADDR_ENGINE_BACKEND_SERVICES);
    if (!services || stall_u64(services) != g_base + ADDR_BACKEND_SERVICES_VTABLE)
        return 0;
    uint64_t c = lookup(services);
    return c && stall_u64(c) == g_base + ADDR_MEDIA_CATALOG_CONTAINER_VTABLE &&
                   stall_u64(c + RS_CONTAINER_LISTENER) == g_base + ADDR_MEDIA_CATALOG_LISTENER_VTABLE
               ? c
               : 0;
}

static uint64_t entry_count(uint64_t catalogue) {
    uint64_t first = stall_u64(catalogue + RS_CATALOGUE_ENTRIES), last = stall_u64(catalogue + RS_CATALOGUE_ENTRIES + 8);
    return last >= first ? (last - first) / RS_CATALOGUE_ENTRY_SIZE : 0;
}

// An engine string: sixteen bytes, the text inline unless the last byte's top bit says heap
// (reference/ReSkate Extension/Settings/replay_drafts.cpp, engine_string).
static int engine_text(uint64_t at, char *out, size_t cap) {
    uint8_t raw[16];
    for (size_t i = 0; i < sizeof(raw); i++)
        raw[i] = (uint8_t)stall_u8(at + i);
    out[0] = '\0';
    if (!(raw[15] & 0x80)) {
        size_t n = 0;
        while (n < 15 && raw[n])
            out[n] = (char)raw[n], n++;
        out[n] = '\0';
        return n != 0;
    }
    uint64_t heap;
    memcpy(&heap, raw, sizeof(heap));
    if (!heap)
        return 0;
    read_cstr(heap, out, cap);
    return out[0] != '\0';
}

static int plausible_path(const char *path) {
    if (path[0] != '/' || !path[1] || strlen(path) >= RS_PATH_MAX)
        return 0;
    for (const char *c = path; *c; c++)
        if ((unsigned char)*c < 0x20 || (unsigned char)*c > 0x7e)
            return 0;
    return 1;
}

// mkdir -p through the game's VFS: the save job makes "<folder>/<id>" with one call, so every level above it has to
// exist already (0x8DC5010 walks no parents; sceKernelMkdir at its back).
static void make_path(vfs_mkdir_fn mkdir, uint64_t vfs, const char *path) {
    char work[RS_PATH_MAX];
    size_t n = strlen(path);
    memcpy(work, path, n + 1);
    while (n > 1 && work[n - 1] == '/')
        work[--n] = '\0';
    for (size_t i = 1; i <= n; i++) {
        if (work[i] != '/' && work[i] != '\0')
            continue;
        char keep = work[i];
        work[i] = '\0';
        unsigned int made = (unsigned int)(mkdir(vfs, work) & 0xff);
        rs_log("OrbiSkate: replay_drafts: mkdir '%s' -> 0x%x%s", work, made, made ? "" : " FAILED");
        work[i] = keep;
    }
}

// What a draft save does with the catalogue's folder: <folder>/<id>/manifest.json, and a failed mkdir there drops
// the save without a trace. Says what the folder is and makes it if it is missing (notes/re/profile_replay_drafts.md).
static void explain_folder(uint64_t catalogue) {
    uint64_t vfs = stall_u64(g_base + ADDR_MEDIA_CATALOG_VFS);
    uint64_t mkdir_at = checked_function("media_catalog_vfs_mkdir");
    char folder[RS_PATH_MAX];
    engine_text(catalogue + RS_CATALOGUE_FOLDER, folder, sizeof(folder));
    rs_log("OrbiSkate: replay_drafts: catalogue folder '%s', vfs 0x%lx, mkdir 0x%lx", folder, (unsigned long)vfs,
           (unsigned long)mkdir_at);
    uint64_t manager = readable(catalogue + RS_CATALOGUE_MANAGER, 8, NULL, NULL) ? stall_u64(catalogue + RS_CATALOGUE_MANAGER) : 0;
    char job_folder[RS_PATH_MAX];
    if (manager && readable(manager + RS_MANAGER_FOLDER, 16, NULL, NULL) &&
        engine_text(manager + RS_MANAGER_FOLDER, job_folder, sizeof(job_folder)) && plausible_path(job_folder))
        rs_log("OrbiSkate: replay_drafts: save jobs use '%s' (manager 0x%lx)", job_folder, (unsigned long)manager);
    if (!vfs || !mkdir_at || !plausible_path(folder)) {
        rs_log("OrbiSkate: replay_drafts: the folder cannot be probed (vfs 0x%lx, mkdir 0x%lx)", (unsigned long)vfs,
               (unsigned long)mkdir_at);
        return;
    }
    make_path((vfs_mkdir_fn)mkdir_at, vfs, folder);
}

// A catalogue entry: the printable runs name its manifest fields (name, uriCode, MIME, media path) and the raw bytes
// show the rest; 0x130 bytes, dumped when an entry appears (notes/re/profile_replay_drafts.md).
static void dump_entry(uint64_t entry) {
    char run[48];
    size_t n = 0;
    for (size_t i = 0; i <= RS_CATALOGUE_ENTRY_SIZE; i++) {
        int c = i < RS_CATALOGUE_ENTRY_SIZE ? (int)stall_u8(entry + i) : 0;
        if (c >= 0x20 && c < 0x7f) {
            if (n + 1 < sizeof(run))
                run[n++] = (char)c;
        } else {
            if (n >= 4) {
                run[n] = '\0';
                rs_log("OrbiSkate: replay_drafts:   entry +0x%03zx text '%s'", i - n, run);
            }
            n = 0;
        }
    }
    for (size_t off = 0; off < RS_CATALOGUE_ENTRY_SIZE; off += 32) {
        char hex[32 * 3 + 1];
        size_t w = 0;
        for (size_t k = 0; k < 32; k++)
            w += (size_t)snprintf(hex + w, sizeof(hex) - w, "%02x ", (unsigned)stall_u8(entry + off + k));
        rs_log("OrbiSkate: replay_drafts:   entry +0x%03zx: %s", off, hex);
    }
}

// Install time, before the level loads: watch the VFS mkdir every catalogue file operation goes through.
void hook_replay_drafts(void) {
    // Six whole prologue instructions, 20 bytes: push rbp / mov rbp,rsp / push r15 / push r14 / push r13 / push r12 / push rbx /
    // sub rsp,0x528. 18 bytes cut the `sub rsp` in half (Detour displaced 20 and the size check refused it, 2026-10-25).
    static const uint8_t displaced[20] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55,
                                          0x41, 0x54, 0x53, 0x48, 0x81, 0xec, 0x28, 0x05, 0x00, 0x00};
    install_logging_hook("replay_drafts", "media_catalog_vfs_mkdir", &g_mkdir_detour, (void *)vfs_mkdir_logged,
                         displaced, sizeof(displaced), &g_mkdir_installed);
}

// Client tick (game thread).
void update_replay_drafts(uint32_t state) {
    static int stage; // 0 waiting, 1 loading, 2 done, -1 off
    static lookup_fn lookup;
    static user_added_fn user_added;
    static uint64_t in_level_at, signed_in_at, watched, seen;
    static uint32_t next_seen;
    static int explained;
    if (stage < 0)
        return;
    if (!lookup) {
        lookup = (lookup_fn)checked_function("media_catalog_lookup");
        user_added = (user_added_fn)checked_function("media_catalog_user_added");
        if (!cfg_enabled("replay_drafts") || !lookup || !user_added) {
            rs_log("OrbiSkate: replay_drafts %s", cfg_enabled("replay_drafts") ? "MISMATCH, off" : "disabled");
            stage = -1;
            return;
        }
    }
    uint64_t container = container_of(lookup);
    uint64_t catalogue = container ? stall_u64(container + RS_CONTAINER_CATALOGUE) : 0;
    if (catalogue && !explained) {
        explained = 1;
        explain_folder(catalogue);
    }
    if (stage == 2) { // say when a draft is saved or deleted
        uint64_t n = catalogue == watched && catalogue ? entry_count(catalogue) : seen;
        if (n != seen) {
            rs_log("OrbiSkate: [+%lu ms] replay_drafts: media catalogue %lu -> %lu entries", elapsed_ms(),
                   (unsigned long)seen, (unsigned long)n);
            static int dumps; // entries dumped this session (the manifest fields of a new one)
            if (n > seen && catalogue == watched && dumps < 6) {
                // The entries just added; a bulk load dumps only its last two, so the export's own entry is not missed.
                uint64_t first = stall_u64(catalogue + RS_CATALOGUE_ENTRIES);
                uint64_t from = n - seen > 2 ? n - 2 : seen;
                for (uint64_t i = from; i < n && dumps < 6; i++, dumps++) {
                    uint64_t at = first + i * RS_CATALOGUE_ENTRY_SIZE;
                    rs_log("OrbiSkate: replay_drafts: entry %lu at 0x%lx", (unsigned long)i, (unsigned long)at);
                    if (readable(at, RS_CATALOGUE_ENTRY_SIZE, NULL, NULL))
                        dump_entry(at);
                }
            }
        }
        seen = n;
        uint32_t next = catalogue == watched && catalogue ? (uint32_t)stall_u32(catalogue + RS_CATALOGUE_NEXT_ID) : 0;
        if (next != next_seen) {
            rs_log("OrbiSkate: [+%lu ms] replay_drafts: entry id %lu -> %lu (a save or duplicate reached the catalogue)",
                   elapsed_ms(), (unsigned long)next_seen, (unsigned long)next);
            next_seen = next;
        }
        return;
    }
    if (stage == 0) {
        if (state != 13) {
            in_level_at = 0;
            return;
        }
        if (!in_level_at)
            in_level_at = elapsed_ms();
        if (elapsed_ms() - in_level_at < RS_SIGN_IN_DELAY_MS)
            return;
        if (!container) {
            static int logged;
            if (!logged) {
                logged = 1;
                uint64_t services = stall_u64(g_base + ADDR_ENGINE_BACKEND_SERVICES);
                int ours = services && stall_u64(services) == g_base + ADDR_BACKEND_SERVICES_VTABLE;
                uint64_t c = ours ? lookup(services) : 0;
                rs_log("OrbiSkate: [+%lu ms] replay_drafts: no media catalogue container (services 0x%lx %s, lookup 0x%lx, "
                       "vtables 0x%lx/0x%lx, expected 0x%lx/0x%lx)",
                       elapsed_ms(), (unsigned long)services, ours ? "ok" : "not the game's", (unsigned long)c,
                       (unsigned long)(c ? stall_u64(c) - g_base : 0),
                       (unsigned long)(c ? stall_u64(c + RS_CONTAINER_LISTENER) - g_base : 0),
                       (unsigned long)ADDR_MEDIA_CATALOG_CONTAINER_VTABLE, (unsigned long)ADDR_MEDIA_CATALOG_LISTENER_VTABLE);
            }
            return;
        }
        if (catalogue) {
            rs_log("OrbiSkate: [+%lu ms] replay_drafts: the game already has a media catalogue", elapsed_ms());
            stage = 2, watched = catalogue, seen = entry_count(catalogue);
            next_seen = (uint32_t)stall_u32(catalogue + RS_CATALOGUE_NEXT_ID);
            return;
        }
        static LocalUser user;
        static const char id[] = "orbiskate";
        memcpy(user.id, id, sizeof(id));
        user.id[15] = (char)(15 - (sizeof(id) - 1)); // inline engine string: 15 - length in the last byte
        LocalUser *held = &user;
        user_added(container, &held);
        if (!stall_u64(container + RS_CONTAINER_CATALOGUE)) {
            rs_log("OrbiSkate: replay_drafts: the game did not make its media catalogue, drafts stay unavailable");
            stage = -1;
            return;
        }
        stage = 1, signed_in_at = elapsed_ms();
        return;
    }
    // stage 1: the first load ends in a task posted to the services; offline it may never run.
    if (!catalogue) {
        rs_log("OrbiSkate: replay_drafts: the media catalogue went away");
        stage = -1;
        return;
    }
    int ready = (int)stall_u8(catalogue + RS_CATALOGUE_READY);
    if (!ready && elapsed_ms() - signed_in_at < RS_READY_WAIT_MS)
        return;
    if (!ready)
        *(volatile uint8_t *)(catalogue + RS_CATALOGUE_READY) = 1;
    stage = 2, watched = catalogue, seen = entry_count(catalogue);
    next_seen = (uint32_t)stall_u32(catalogue + RS_CATALOGUE_NEXT_ID);
    rs_log("OrbiSkate: [+%lu ms] replay_drafts: media catalogue 0x%lx ready, %lu entries%s", elapsed_ms(),
           (unsigned long)catalogue, (unsigned long)seen, ready ? "" : " (its load never reported back: marked ready)");
}
#else
void update_replay_drafts(uint32_t state) { (void)state; }
void hook_replay_drafts(void) {}
#endif
