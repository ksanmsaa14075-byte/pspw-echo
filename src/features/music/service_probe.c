// SPDX-License-Identifier: GPL-3.0-or-later

// Route C (notes/re/music_spotify_ps4_app.md §4): drive the game's already-loaded libSceMusicCoreServerClientJsEx from the
// game thread. JsEx is the event channel to SceMusicCoreServer, which forwards Webcore sonybgm controls to the Spotify core.
// The earlier attempt ran on the plugin monitor thread (forbidden by CLAUDE.md) and both failed (not initialised) and froze
// the splash; music_jsex_tick() runs from on_client_tick instead, once, a few seconds in, gated by config music_service_probe.
// First test only: initialise + register, ping (Internal {"cmd":0}), log the results. No transport control yet.

#include "core/common.h"
#include "core/config.h"
#include "features/music/music.h"
#include "plugin/log.h"

#include <orbis/Sysmodule.h>
#include <string.h>

// JsEx RegistEventCallback(a1=event_name, a2=callback, a3=int, a4=qword, a5=client_name). a1 && a2 must be non-null or it
// returns 0x80FD0001 without registering; whenever the singleton is null it first runs the initialiser (operator new + ctor,
// which only sets up a mutex/event flag and stores a3/a4/a5 — no IPMI connect, that happens on the first TriggerEvent).
// RegistEventCallback(a1=core_name, a2=callback, a3=int, a4=qword, a5=client_name). a1 is the CORE name used by the precheck
// (sub_401E60) to CheckCoreStatus + connect to "SceMusicCoreServer"; registering "Internal" earlier was wrong and TriggerEvent
// returned 0x80fd0008. TriggerEvent(a1=event_name "Webcore"/"Zeroconf", a2=json). CheckCoreStatus(a1=core_name). TryLoadCore().
typedef int32_t (*regist_cb_fn)(const char *name, void *cb, int32_t a3, uint64_t a4, const char *client);
typedef int32_t (*trigger_fn)(const char *name, const char *json);
typedef int32_t (*status_fn)(const char *core_name);

// First 16 bytes of RegistEventCallback in the dumped .sprx (IDB c29f471b1270). Verified before any call (CLAUDE.md).
static const uint8_t k_regist_expect[16] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56,
                                            0x53, 0x50, 0x4c, 0x8d, 0x3d, 0x97, 0xa7, 0x00};
#define RS_JSEX_SINGLETON_OFF 0xA7A8 // qword_40C068 - RegistEventCallback, from the IDB (diagnostic read only)
#define RS_MCS_MARKER "/data/OrbiSkate/probe/music_jsex.started"
#define RS_MCS_LOAD_MARKER "/data/OrbiSkate/probe/music_sysmod.load" // guards the one sysmodule load; a hang must not repeat

static void rs_jsex_event_cb(void *a, void *b) {
    (void)a;
    (void)b; // never relied on; only needed so RegistEventCallback registers instead of returning bad-arg
}

// sceKernelGetModuleList returns 1 on console, so brute-force the handles. They are not capped at 512: with the Spotify app
// also running the game has more modules loaded and JsEx lands past 511, so scan wide.
#define RS_MOD_SCAN_MAX 2048

static int32_t find_jsex_handle(void) {
    for (int h = 0; h < RS_MOD_SCAN_MAX; h++) {
        OrbisKernelModuleInfo info;
        memset(&info, 0, sizeof(info));
        info.size = sizeof(info);
        if (sceKernelGetModuleInfo((OrbisKernelModule)h, &info) == 0 && strstr(info.name, "MusicCoreServerClientJsEx"))
            return h;
    }
    return -1;
}

// Diagnostic on give-up: log every loaded module whose name mentions music/sp, with its handle.
static void dump_music_modules(void) {
    for (int h = 0; h < RS_MOD_SCAN_MAX; h++) {
        OrbisKernelModuleInfo info;
        memset(&info, 0, sizeof(info));
        info.size = sizeof(info);
        if (sceKernelGetModuleInfo((OrbisKernelModule)h, &info) == 0 &&
            (strstr(info.name, "usic") || strstr(info.name, "Sp")))
            rs_log("OrbiSkate: music jsex: module %d '%s'", h, info.name);
    }
}

static void run_once(int32_t jsex) {
    int32_t fd = sceKernelOpen(RS_MCS_MARKER, 0 /* O_RDONLY */, 0);
    if (fd >= 0) {
        sceKernelClose(fd);
        rs_log("OrbiSkate: music jsex: %s exists, a previous call did not return: skipped", RS_MCS_MARKER);
        return;
    }
    void *regist = NULL, *trig = NULL, *status = NULL;
    if (sceKernelDlsym(jsex, "sceMusicCoreServerRegistEventCallback", &regist) ||
        sceKernelDlsym(jsex, "sceMusicCoreServerTriggerEventSync", &trig) ||
        sceKernelDlsym(jsex, "sceMusicCoreServerCheckCoreStatus", &status) || !regist || !trig || !status) {
        rs_log("OrbiSkate: music jsex: dlsym failed (regist %p trig %p status %p)", regist, trig, status);
        return;
    }
    const uint8_t *code = (const uint8_t *)regist;
    if (memcmp(code, k_regist_expect, sizeof(k_regist_expect)) != 0) {
        rs_log("OrbiSkate: music jsex: RegistEventCallback %p bytes %02x %02x %02x %02x %02x %02x %02x %02x do not match the "
               "IDB, not calling", regist, code[0], code[1], code[2], code[3], code[4], code[5], code[6], code[7]);
        return;
    }

    sceKernelMkdir("/data/OrbiSkate/probe", 0777);
    fd = sceKernelOpen(RS_MCS_MARKER, RS_O_WRONLY | RS_O_CREAT | RS_O_TRUNC, 0666);
    if (fd >= 0)
        sceKernelClose(fd);

    // Init + register under the Spotify core name. The precheck routes the trigger to this core.
    int32_t rc = ((regist_cb_fn)regist)("SceSpcPlayerCore", (void *)rs_jsex_event_cb, 0, 0, "OrbiSkate");
    rs_log("OrbiSkate: music jsex: RegistEventCallback(SceSpcPlayerCore) -> 0x%x", (unsigned)rc);

    // Which core name does SceMusicCoreServer accept? (launch Spotify first so a core is running.)
    static const char *const cand[] = {"SceSpcPlayerCore", "NPXS20981", "sonybgm", "NPXS21007"};
    for (unsigned i = 0; i < sizeof(cand) / sizeof(cand[0]); i++)
        rs_log("OrbiSkate: music jsex: CheckCoreStatus(%s) -> 0x%x", cand[i], (unsigned)((status_fn)status)(cand[i]));

    // Control attempt: Webcore sonybgm func 3 = pause (notes/re/music_spotify_ps4_app.md §4).
    rc = ((trigger_fn)trig)("Webcore", "{\"ns\":\"sonybgm\",\"func\":3,\"args\":[]}");
    rs_log("OrbiSkate: music jsex: TriggerEventSync(Webcore sonybgm pause) -> 0x%x", (unsigned)rc);

    sceKernelUnlink(RS_MCS_MARKER);
    rs_log("OrbiSkate: music jsex: done");
}

// Load the music player service once, on the game thread (CLAUDE.md: this is where modules that talk to the game belong; the
// earlier monitor-thread load froze the splash). Marker-guarded so a hang never repeats at the next boot. Returns loading rc.
static int32_t load_music_service(void) {
    int32_t fd = sceKernelOpen(RS_MCS_LOAD_MARKER, 0 /* O_RDONLY */, 0);
    if (fd >= 0) {
        sceKernelClose(fd);
        rs_log("OrbiSkate: music jsex: %s exists, a previous load did not return: not loading", RS_MCS_LOAD_MARKER);
        return -1;
    }
    sceKernelMkdir("/data/OrbiSkate/probe", 0777);
    fd = sceKernelOpen(RS_MCS_LOAD_MARKER, RS_O_WRONLY | RS_O_CREAT | RS_O_TRUNC, 0666);
    if (fd >= 0)
        sceKernelClose(fd);
    rs_log("OrbiSkate: music jsex: loading MUSIC_PLAYER_SERVICE (0xDD)");
    int32_t rc = sceSysmoduleLoadModule(ORBIS_SYSMODULE_MUSIC_PLAYER_SERVICE);
    sceKernelUnlink(RS_MCS_LOAD_MARKER); // the load returned: safe at the next boot
    rs_log("OrbiSkate: music jsex: sceSysmoduleLoadModule(0xDD) -> 0x%x", (unsigned)rc);
    return rc;
}

// Called every client tick on the game thread (client_tick.c). From ~20 s in: look for JsEx; if the game has not brought it
// in, load the music player service once; keep looking until found (then run the one-shot), or give up at ~120 s.
void music_jsex_tick(void) {
    static int done, load_tried;
    static unsigned ticks;
    if (done || !cfg_enabled("music_service_probe"))
        return;
    if (ticks++ < 600)
        return;
    int32_t jsex = find_jsex_handle();
    if (jsex >= 0) {
        done = 1;
        run_once(jsex);
        return;
    }
    if (!load_tried) {
        load_tried = 1;
        if (load_music_service() < 0)
            done = 1; // marker says a previous load hung; do not retry
        return;
    }
    if (ticks > 3600) {
        done = 1;
        rs_log("OrbiSkate: music jsex: JsEx not loaded after ~120 s, giving up");
        dump_music_modules();
    }
}
