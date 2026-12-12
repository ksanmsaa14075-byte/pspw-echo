// SPDX-License-Identifier: GPL-3.0-or-later

// Route C (notes/re/music_spotify_ps4_app.md §4): drive libSceMusicCoreServerClientJsEx from the game thread. JsEx is the
// event channel to the SceMusicCoreServer IPMI service, which forwards Webcore sonybgm controls to the Spotify core.
// The earlier attempt ran on the plugin monitor thread (forbidden by CLAUDE.md) and both failed (not initialised) and froze
// the splash; music_jsex_tick() runs from on_client_tick instead, once, ~20 s in, gated by config music_service_probe.
// Relying on the MUSIC_PLAYER_SERVICE sysmodule to pull JsEx in transitively proved unreliable (present at run 3928cf0,
// absent after), so JsEx is loaded by name here and its handle held. First test: register under the Spotify core name,
// probe CheckCoreStatus for the accepted core name, attempt one Webcore sonybgm pause. Log everything.

#include "core/common.h"
#include "core/config.h"
#include "features/music/music.h"
#include "plugin/log.h"

#include <orbis/Sysmodule.h>
#include <string.h>

// RegistEventCallback(a1=core_name, a2=callback, a3=int, a4=qword, a5=client_name). a1 is the CORE name used by the precheck
// (sub_401E60) to CheckCoreStatus + connect to "SceMusicCoreServer"; registering "Internal" earlier was wrong and
// TriggerEventSync returned 0x80fd0008. TriggerEvent(a1=event_name "Webcore"/"Zeroconf", a2=json). CheckCoreStatus(a1=core).
typedef int32_t (*regist_cb_fn)(const char *name, void *cb, int32_t a3, uint64_t a4, const char *client);
typedef int32_t (*trigger_fn)(const char *name, const char *json);
typedef int32_t (*status_fn)(const char *core_name);
typedef int64_t (*loadcore_fn)(void); // TryLoadCore(): runs the precheck (IPMI connect to SceMusicCoreServer) + loads the core

// First 16 bytes of RegistEventCallback in the dumped .sprx (IDB c29f471b1270). Verified before any call (CLAUDE.md).
static const uint8_t k_regist_expect[16] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56,
                                            0x53, 0x50, 0x4c, 0x8d, 0x3d, 0x97, 0xa7, 0x00};
#define RS_MCS_MARKER "/data/OrbiSkate/probe/music_jsex.started"
#define RS_MCS_LOAD_MARKER "/data/OrbiSkate/probe/music_jsex.load" // guards the one load; a hang must not repeat at next boot

static void rs_jsex_event_cb(void *a, void *b) {
    (void)a;
    (void)b; // never relied on; only needed so RegistEventCallback registers instead of returning bad-arg
}

static void run_once(int32_t jsex) {
    int32_t fd = sceKernelOpen(RS_MCS_MARKER, 0 /* O_RDONLY */, 0);
    if (fd >= 0) {
        sceKernelClose(fd);
        rs_log("OrbiSkate: music jsex: %s exists, a previous call did not return: skipped", RS_MCS_MARKER);
        return;
    }
    void *regist = NULL, *trig = NULL, *status = NULL, *loadcore = NULL;
    if (sceKernelDlsym(jsex, "sceMusicCoreServerRegistEventCallback", &regist) ||
        sceKernelDlsym(jsex, "sceMusicCoreServerTriggerEventSync", &trig) ||
        sceKernelDlsym(jsex, "sceMusicCoreServerCheckCoreStatus", &status) ||
        sceKernelDlsym(jsex, "sceMusicCoreServerTryLoadCore", &loadcore) || !regist || !trig || !status || !loadcore) {
        rs_log("OrbiSkate: music jsex: dlsym failed (regist %p trig %p status %p loadcore %p)", regist, trig, status,
               loadcore);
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

    // Force the IPMI connect to SceMusicCoreServer + load the registered core. Without this the standalone CheckCoreStatus
    // below can only return 0x80fd0009 (singleton not connected); after it, CheckCoreStatus reflects the real core status, so
    // it disambiguates a wrong core name (one returns 0x0) from a connect/authority wall (all still 0x80fd0009).
    int64_t lc = ((loadcore_fn)loadcore)();
    rs_log("OrbiSkate: music jsex: TryLoadCore() -> 0x%llx", (unsigned long long)lc);

    static const char *const cand[] = {"SceSpcPlayerCore", "SceSpcPlayerCoreMain", "SceSpcMain",
                                       "sonybgm",          "NPXS20981",            "NPXS21007"};
    for (unsigned i = 0; i < sizeof(cand) / sizeof(cand[0]); i++)
        rs_log("OrbiSkate: music jsex: CheckCoreStatus(%s) -> 0x%x", cand[i], (unsigned)((status_fn)status)(cand[i]));

    // Control attempt: Webcore sonybgm func 3 = pause (notes/re/music_spotify_ps4_app.md §4).
    rc = ((trigger_fn)trig)("Webcore", "{\"ns\":\"sonybgm\",\"func\":3,\"args\":[]}");
    rs_log("OrbiSkate: music jsex: TriggerEventSync(Webcore sonybgm pause) -> 0x%x", (unsigned)rc);

    sceKernelUnlink(RS_MCS_MARKER);
    rs_log("OrbiSkate: music jsex: done");
}

// Load JsEx directly and return its handle, on the game thread (CLAUDE.md: modules that talk to the game belong here).
// LoadStartModule returns the existing handle if the module is already mapped (same idiom as overlay gpu), so this covers
// both the fresh and the already-loaded case without the flaky transitive load. 0xDD is still loaded first so the music core
// server environment is up. Marker-guarded so a hang never repeats at the next boot. Returns the JsEx handle (>0) or <=0.
static int32_t load_jsex(void) {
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

    int32_t rc = sceSysmoduleLoadModule(ORBIS_SYSMODULE_MUSIC_PLAYER_SERVICE);
    rs_log("OrbiSkate: music jsex: sceSysmoduleLoadModule(0xDD) -> 0x%x", (unsigned)rc);

    static const char *const names[] = {
        "libSceMusicCoreServerClientJsEx.sprx",
        "/system/common/lib/libSceMusicCoreServerClientJsEx.sprx",
        "/system/priv/lib/libSceMusicCoreServerClientJsEx.sprx",
    };
    int32_t handle = -1;
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        handle = (int32_t)sceKernelLoadStartModule(names[i], 0, NULL, 0, NULL, NULL);
        rs_log("OrbiSkate: music jsex: LoadStartModule('%s') -> handle %d", names[i], handle);
        if (handle > 0)
            break;
    }
    sceKernelUnlink(RS_MCS_LOAD_MARKER); // the load returned: safe at the next boot
    return handle;
}

// Called every client tick on the game thread (client_tick.c). ~20 s in (past the splash), load JsEx once and run the
// one-shot probe. One shot: done is set whatever the outcome.
void music_jsex_tick(void) {
    static int done;
    static unsigned ticks;
    if (done || !cfg_enabled("music_service_probe"))
        return;
    if (ticks++ < 600)
        return;
    done = 1;
    int32_t jsex = load_jsex();
    if (jsex > 0)
        run_once(jsex);
    else
        rs_log("OrbiSkate: music jsex: JsEx not loaded (handle %d), nothing to drive", jsex);
}
