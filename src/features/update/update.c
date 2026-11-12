// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"

#include "core/sha256.h"
#include "core/version.h"
#include "features/update/update.h"
#include "plugin/notify.h"

#define RS_UPDATE_DIR RS_LOG_DIR "/update"
#define RS_UPDATE_MANIFEST RS_UPDATE_DIR "/updates.txt"
#define RS_UPDATE_PRX RS_UPDATE_DIR "/orbiskate.prx"
#define RS_UPDATE_RECORD RS_UPDATE_DIR "/staged.ini"
#define RS_UPDATE_URL RS_UPDATE_CHANNEL_URL "/updates.txt"

// Where GoldHEN loads this plugin from (plugins.ini). The rename only changes the directory entry: the copy the loader
// already mapped stays alive, so the new build is what the next start of the game loads.
#define RS_PLUGIN_PATH "/data/GoldHEN/plugins/orbiskate.prx"
#define RS_PLUGIN_BACKUP RS_PLUGIN_PATH ".bak"

// SELF header (create-fself output), the first four bytes of every .prx: a truncated or wrong download is refused before
// it can replace a working plugin.
static const uint8_t RS_SELF_MAGIC[4] = {0x4f, 0x15, 0x3d, 0x1d};

static volatile int s_state = UPDATE_IDLE;
static volatile int s_request;
static char s_latest[24];
// Version installed by install_staged() this boot: the running build is still the old one, so the check must not download
// the same file again (the manifest keeps naming it until this session ends).
static char s_installed[24];
// Only the check of the session's start speaks to the player (the third and fourth toasts, after the two of
// plugin_load): a check the menu asks for just refreshes the tile, and the six-hourly one stays silent.
static int s_announce;

// ---------------------------------------------------------------- small file helpers

static int read_text(const char *path, char *buf, size_t size) {
    const int32_t fd = sceKernelOpen(path, 0, 0);
    if (fd < 0)
        return -1;
    const int32_t n = sceKernelRead(fd, buf, size - 1);
    sceKernelClose(fd);
    if (n < 0)
        return -1;
    buf[n] = 0;
    return n;
}

static int write_text(const char *path, const char *text) {
    const int32_t fd = sceKernelOpen(path, RS_O_WRONLY | RS_O_CREAT | RS_O_TRUNC, 0666);
    if (fd < 0)
        return 0;
    const size_t len = strlen(text);
    const int ok = (size_t)sceKernelWrite(fd, text, len) == len;
    sceKernelClose(fd);
    return ok;
}

// The `.bak` copy of the plugin: written before the swap, so a build that does not start can be put back by FTP.
static int copy_file(const char *from, const char *to) {
    const int32_t in = sceKernelOpen(from, 0, 0);
    if (in < 0)
        return 0;
    const int32_t out = sceKernelOpen(to, RS_O_WRONLY | RS_O_CREAT | RS_O_TRUNC, 0777);
    if (out < 0) {
        sceKernelClose(in);
        return 0;
    }
    static uint8_t buf[64 * 1024];
    int ok = 1;
    for (;;) {
        const int32_t n = sceKernelRead(in, buf, sizeof(buf));
        if (n < 0 || (n > 0 && (int64_t)sceKernelWrite(out, buf, (size_t)n) != n)) {
            ok = 0;
            break;
        }
        if (n == 0)
            break;
    }
    sceKernelClose(in);
    sceKernelClose(out);
    if (!ok)
        sceKernelUnlink(to);
    return ok;
}

// `key=value` of the manifest or of the staged record, one per line. Returns 1 when the key is there.
static int kv(const char *text, const char *key, char *out, size_t size) {
    const size_t klen = strlen(key);
    for (const char *p = text; *p;) {
        const char *end = strchr(p, '\n');
        const size_t len = end ? (size_t)(end - p) : strlen(p);
        if (len > klen && p[klen] == '=' && strncmp(p, key, klen) == 0) {
            size_t n = len - klen - 1;
            if (n > size - 1)
                n = size - 1;
            memcpy(out, p + klen + 1, n);
            out[n] = 0;
            return 1;
        }
        if (!end)
            break;
        p = end + 1;
    }
    return 0;
}

// ---------------------------------------------------------------- versions

static void parse_version(const char *s, int out[3]) {
    out[0] = out[1] = out[2] = 0;
    while (*s && (*s < '0' || *s > '9'))
        s++; // skips a leading "v" and any prefix
    for (int i = 0; i < 3 && *s; i++) {
        int v = 0;
        while (*s >= '0' && *s <= '9')
            v = v * 10 + (*s++ - '0');
        out[i] = v;
        if (*s != '.')
            break;
        s++;
    }
}

// -1 / 0 / 1, on the first three numbers: "0.2.0" > "0.1.9", "v0.2" == "0.2.0".
static int version_cmp(const char *a, const char *b) {
    int x[3], y[3];
    parse_version(a, x);
    parse_version(b, y);
    for (int i = 0; i < 3; i++)
        if (x[i] != y[i])
            return x[i] < y[i] ? -1 : 1;
    return 0;
}

// ---------------------------------------------------------------- install

// A build downloaded by a previous run of the game, checked again here: the SHA-256 catches a file cut short by a crash
// or by the console being switched off, and the SELF magic catches anything that is not a plugin.
static int install_staged(void) {
    char record[256], version[24] = "", sha[80] = "", size_text[24] = "";
    if (read_text(RS_UPDATE_RECORD, record, sizeof(record)) <= 0)
        return 0; // nothing staged
    if (!kv(record, "version", version, sizeof(version)) || !kv(record, "sha256", sha, sizeof(sha)) ||
        !kv(record, "size", size_text, sizeof(size_text))) {
        rs_log("OrbiSkate: update: staged record unreadable, dropped");
        sceKernelUnlink(RS_UPDATE_RECORD);
        sceKernelUnlink(RS_UPDATE_PRX);
        return 0;
    }
    char hex[65];
    uint64_t size = 0;
    const uint64_t want = (uint64_t)strtoull(size_text, NULL, 10);
    if (!rs_sha256_file(RS_UPDATE_PRX, hex, &size) || size != want || strcmp(hex, sha) != 0) {
        rs_log("OrbiSkate: update: staged %s does not verify (%lu bytes, want %lu), dropped", version,
               (unsigned long)size, (unsigned long)want);
        sceKernelUnlink(RS_UPDATE_RECORD);
        sceKernelUnlink(RS_UPDATE_PRX);
        return 0;
    }
    char head[4];
    const int32_t fd = sceKernelOpen(RS_UPDATE_PRX, 0, 0);
    if (fd < 0 || sceKernelRead(fd, head, sizeof(head)) != (int32_t)sizeof(head)) {
        if (fd >= 0)
            sceKernelClose(fd);
        rs_log("OrbiSkate: update: staged %s unreadable, kept for the next start", version);
        return 0;
    }
    sceKernelClose(fd);
    if (memcmp(head, RS_SELF_MAGIC, sizeof(head)) != 0) {
        rs_log("OrbiSkate: update: staged %s is not a plugin (magic %02x %02x %02x %02x), dropped", version, head[0],
               head[1], head[2], head[3]);
        sceKernelUnlink(RS_UPDATE_RECORD);
        sceKernelUnlink(RS_UPDATE_PRX);
        return 0;
    }
    // The build in place is copied aside first: if the new one does not boot, /data/GoldHEN/plugins/orbiskate.prx.bak
    // is a working plugin again (FTP it back over orbiskate.prx).
    sceKernelUnlink(RS_PLUGIN_BACKUP);
    if (!copy_file(RS_PLUGIN_PATH, RS_PLUGIN_BACKUP)) {
        rs_log("OrbiSkate: update: cannot back up %s, install of %s postponed", RS_PLUGIN_PATH, version);
        return 0;
    }
    const int had_previous = sceKernelUnlink(RS_PLUGIN_PATH) == 0;
    if (sceKernelRename(RS_UPDATE_PRX, RS_PLUGIN_PATH) < 0) {
        if (had_previous)
            copy_file(RS_PLUGIN_BACKUP, RS_PLUGIN_PATH); // the previous build goes back in place
        rs_log("OrbiSkate: update: cannot write %s, install of %s postponed", RS_PLUGIN_PATH, version);
        return 0;
    }
    // The staged file was created 0666; GoldHEN's loader needs the exec bit (klog: VOP_ACCESS() error, 0x8002000d).
    sceKernelChmod(RS_PLUGIN_PATH, 0777);
    sceKernelUnlink(RS_UPDATE_RECORD);
    snprintf(s_installed, sizeof(s_installed), "%s", version);
    s_state = UPDATE_STAGED; // installed on disk, this session still runs the previous build
    rs_log("OrbiSkate: update: %s installed, %s kept as the previous build", version, RS_PLUGIN_BACKUP);
    return 1;
}

// ---------------------------------------------------------------- check and download

// The one line the player reads at every start when there is nothing to install: the build in place is the newest one
// the manifest knows (or no release is published yet, which for a console means the same thing).
static void announce_current(void) {
    if (s_announce)
        rs_notify("version " RS_VERSION " - already up to date");
}

static void check_once(void) {
    sceKernelMkdir(RS_UPDATE_DIR, 0777); // RS_LOG_DIR is created by rs_log at start
    if (!rs_download(RS_UPDATE_URL, RS_UPDATE_MANIFEST)) {
        // 404 covers both states where there is nothing to install: no tagged release yet, and a main repository that is
        // not public yet (the raw URL of a private repository reads as "not found" for an anonymous console). Any other
        // status (offline, server error) is a real failure.
        if (rs_download_status() == 404) {
            rs_log("OrbiSkate: update: no release published yet, %s stays as is", RS_VERSION);
            s_state = UPDATE_UNPUBLISHED;
            announce_current();
        } else {
            s_state = UPDATE_FAILED;
        }
        return; // the previous manifest stays: a console offline at boot keeps what it knows
    }
    static char text[1024];
    if (read_text(RS_UPDATE_MANIFEST, text, sizeof(text)) <= 0) {
        s_state = UPDATE_FAILED;
        return;
    }
    char version[24] = "", game[8] = "", url[192] = "", sha[80] = "", size_text[24] = "";
    if (!kv(text, "version", version, sizeof(version)) || !kv(text, "prx", url, sizeof(url)) ||
        !kv(text, "sha256", sha, sizeof(sha)) || !kv(text, "size", size_text, sizeof(size_text))) {
        rs_log("OrbiSkate: update: manifest incomplete, ignored");
        s_state = UPDATE_FAILED;
        return;
    }
    kv(text, "game", game, sizeof(game));
    snprintf(s_latest, sizeof(s_latest), "%s", version);
    if (version_cmp(version, s_installed[0] ? s_installed : RS_VERSION) <= 0) {
        rs_log("OrbiSkate: update: %s is the newest build (this one is %s)", version, RS_VERSION);
        s_state = UPDATE_CURRENT;
        announce_current();
        return;
    }
    if (game[0] && strcmp(game, RS_GAME_VER) != 0) {
        rs_log("OrbiSkate: update: newest build %s is for game %s, this plugin is for %s", version, game, RS_GAME_VER);
        s_state = UPDATE_CURRENT;
        announce_current(); // nothing to install for this game update
        return;
    }
    rs_log("OrbiSkate: update: %s is available (this build is %s)", version, RS_VERSION);
    s_state = UPDATE_AVAILABLE;
    if (!cfg_enabled("auto_update")) {
        rs_notify("OrbiSkate update available\nOpen the menu: HOME > ORBISKATE");
        return;
    }
    s_state = UPDATE_DOWNLOADING;
    char message[64];
    snprintf(message, sizeof(message), "version %s - updating", version);
    rs_notify(message);
    if (!rs_download(url, RS_UPDATE_PRX)) {
        s_state = UPDATE_FAILED;
        return;
    }
    char hex[65];
    uint64_t size = 0;
    const uint64_t want = (uint64_t)strtoull(size_text, NULL, 10);
    if (!rs_sha256_file(RS_UPDATE_PRX, hex, &size) || size != want || strcmp(hex, sha) != 0) {
        rs_log("OrbiSkate: update: download of %s does not verify (%lu bytes, want %lu), dropped", version,
               (unsigned long)size, (unsigned long)want);
        sceKernelUnlink(RS_UPDATE_PRX);
        s_state = UPDATE_FAILED;
        return;
    }
    char record[256];
    snprintf(record, sizeof(record), "version=%s\nsha256=%s\nsize=%lu\n", version, sha, (unsigned long)size);
    if (!write_text(RS_UPDATE_RECORD, record)) {
        rs_log("OrbiSkate: update: cannot write %s, update dropped", RS_UPDATE_RECORD);
        sceKernelUnlink(RS_UPDATE_PRX);
        s_state = UPDATE_FAILED;
        return;
    }
    s_state = UPDATE_STAGED;
    // Installed right away rather than at the next start: the rename only changes the directory entry, the copy this
    // session already mapped stays alive, so the next start of the game runs the new build and one relaunch is enough.
    const int installed = install_staged();
    rs_log("OrbiSkate: update: %s downloaded and verified, %s", version,
           installed ? "installed" : "kept for the next start");
    rs_notify("Relaunch your game to apply the update");
}

// Waits 10 s at a time so a menu request (or the end of the boot storm) is seen without a flag per slice. 6 hours between
// two checks: the manifest is a few hundred bytes, but there is no point asking more often for a fan project's releases.
#define RS_UPDATE_SLICES 2160

static void *update_thread(void *arg) {
    install_staged(); // first thing: the rename only matters for the next start anyway
    sceKernelUsleep(6 * 1000000); // let the game finish booting before touching the network
    int slices = RS_UPDATE_SLICES;
    s_announce = 1; // the first check of the session is the one the player hears (third toast, or third and fourth)
    for (;;) {
        if (s_request) { // the menu asks even when update_check is off
            s_request = 0;
            slices = 0;
            check_once();
        } else if (slices >= RS_UPDATE_SLICES && cfg_enabled("update_check")) {
            slices = 0;
            check_once();
        }
        s_announce = 0; // from now on the tile is the only thing that changes
        sceKernelUsleep(10 * 1000000);
        slices++;
    }
    return NULL;
}

// Its own buffers are file-scope: the thread only needs room for the HTTP and SHA-256 calls it makes.
#define RS_UPDATE_STACK_SIZE (64u * 1024u)
int update_start(void) { return rs_thread_start(update_thread, NULL, RS_UPDATE_STACK_SIZE, "rs_update"); }
int update_state(void) { return s_state; }
const char *update_version(void) { return RS_VERSION; }
const char *update_latest(void) { return s_latest; }
void update_request_check(void) { s_request = 1; }

const char *update_state_text(void) {
    switch (s_state) {
    case UPDATE_CURRENT:
    case UPDATE_UNPUBLISHED: // no release published yet: this build is the newest one there is
        return "up to date";
    case UPDATE_AVAILABLE:
        return "update available, press Cross";
    case UPDATE_DOWNLOADING:
        return "downloading the update";
    case UPDATE_STAGED:
        return "update ready, restart the game";
    case UPDATE_FAILED:
        return "check failed, press Cross to retry";
    default:
        return "checking at start-up";
    }
}
