// SPDX-License-Identifier: GPL-3.0-or-later

// Probe (config key music_service_probe): drive Spotify from the game through the already-loaded libSceMusicCoreServerClientJsEx.
// It walks the loaded music modules, then on a dedicated thread sends an Internal {"cmd":0} ping and a Webcore sonybgm pause to the
// SceMusicCoreServer IPMI server. One thread, once, the result in the log. See notes/re/music_ps4_service.md and
// notes/re/music_spotify_ps4_app.md. First console test of the JsEx control path.

#include "core/common.h"
#include "core/config.h"
#include "features/music/music.h"
#include "plugin/log.h"

#include <orbis/Sysmodule.h>
#include <string.h>

// Names from the OpenOrbis 0.5.4 stubs (libSceMusicCoreServerClient.so, libSceMusicPlayerService.so, libSceCustomMusicCore.so).
static const char *const k_names[] = {
    "sceMusicCoreServerInitialize",
    "sceMusicCoreServerGetPlayStatus",
    "sceMusicCoreServerGetSpTrackInfo",
    "sceMusicCoreServerGetEvent",
    "sceMusicCoreServerPlayControl",
    "sceMusicCoreServerPlaySpUri",
    "sceMusicPlayerServiceInitialize",
    "sceMusicPlayerServiceGetCurrentPlayStatus",
    "sceMusicPlayerServiceGetTrackInfo",
    "sceCustomMusicCoreGetBgmAuthorityStatus",
    "sceCustomMusicCoreGetSystemAudioVolume",
};

static void try_symbols(int32_t handle, const char *label) {
    for (size_t i = 0; i < sizeof(k_names) / sizeof(k_names[0]); i++) {
        void *at = NULL;
        int32_t rc = sceKernelDlsym(handle, k_names[i], &at);
        if (rc == 0 && at)
            rs_log("OrbiSkate: music service: %s: %s -> %p", label, k_names[i], at);
    }
}

// Writes each readable segment of the module to /data/OrbiSkate/modules/<name>.seg<i> (read-only on the game's memory), so the exports'
// signatures can be worked out offline in IDA. The files are the system's own code: they stay on the console and out of git.
__attribute__((unused)) static void dump_segments(const OrbisKernelModuleInfo *info) {
    sceKernelMkdir("/data/OrbiSkate/modules", 0777);
    for (uint32_t i = 0; i < info->segmentCount && i < 4; i++) {
        const OrbisKernelModuleSegmentInfo *sg = &info->segmentInfo[i];
        char path[320];
        snprintf(path, sizeof(path), "/data/OrbiSkate/modules/%s.seg%u", info->name, (unsigned)i);
        int32_t fd = sceKernelOpen(path, RS_O_WRONLY | RS_O_CREAT | RS_O_TRUNC, 0666);
        size_t done = 0;
        while (fd >= 0 && done < sg->size) {
            int64_t w = sceKernelWrite(fd, (const uint8_t *)sg->address + done, sg->size - done > 65536u ? 65536u : sg->size - done);
            if (w <= 0)
                break;
            done += (size_t)w;
        }
        if (fd >= 0)
            sceKernelClose(fd);
        rs_log("OrbiSkate: music service: dump %s base %p size 0x%x prot %d: %zu bytes (fd %d)", path, sg->address, (unsigned)sg->size,
               (int)sg->prot, done, fd);
    }
}

#define RS_MCS_MARKER "/data/OrbiSkate/probe/music_jsex.started"

// JsEx control test of notes/re/music_spotify_ps4_app.md. libSceMusicCoreServerClient is not loadable by the game (ENOEXEC), but
// libSceMusicCoreServerClientJsEx is already loaded (sysmodule 0xDD) and is a second IPMI client of SceMusicCoreServer. Exports and
// signatures from its IDB (spotifyps4/syslib/...JsEx.sprx.i64):
//   RegistEventCallback(cb, cb_arg, u32 mode, qword, const char *client_name): creates the client singleton (cb/arg may be 0).
//   TriggerEventSync(const char *name /* <=31 */, const char *json /* <=3795 */): connects on the calling thread, sends, returns rc.
// The Spotify core (eboot2 rs_spc_ReceiveRequest) accepts only the event names Internal/Webcore/Zeroconf. Internal {"cmd":0} is a
// ping with no side effect (-> Internal_ok, rc 0). Webcore carries the sonybgm control protocol: func 3 = pause.
// The connect uses sceLncUtilInitialize; if it hangs it hangs THIS probe thread, not the game thread. The marker is written before
// the first call and removed after, so a run that hangs there is not repeated at the next boot.
static void call_music_jsex(int32_t jsex_handle) {
    if (jsex_handle <= 0) {
        rs_log("OrbiSkate: music service: no JsEx module handle, skip");
        return;
    }
    int32_t fd = sceKernelOpen(RS_MCS_MARKER, 0 /* O_RDONLY */, 0);
    if (fd >= 0) {
        sceKernelClose(fd);
        rs_log("OrbiSkate: music service: %s exists, a previous JsEx call did not return: skipped", RS_MCS_MARKER);
        return;
    }
    void *regist = NULL, *trig = NULL;
    if (sceKernelDlsym(jsex_handle, "sceMusicCoreServerRegistEventCallback", &regist) ||
        sceKernelDlsym(jsex_handle, "sceMusicCoreServerTriggerEventSync", &trig) || !regist || !trig) {
        rs_log("OrbiSkate: music service: JsEx dlsym failed (regist %p trig %p)", regist, trig);
        return;
    }
    sceKernelMkdir("/data/OrbiSkate/probe", 0777);
    fd = sceKernelOpen(RS_MCS_MARKER, RS_O_WRONLY | RS_O_CREAT | RS_O_TRUNC, 0666);
    if (fd >= 0)
        sceKernelClose(fd);

    // Create the client singleton. cb=arg=0 returns bad-arg (0x80FD0001) but still creates the client (sub_401AB0 runs first);
    // we only need the singleton for TriggerEvent. mode 0, qword 0, client name "OrbiSkate".
    int32_t rc = ((int32_t (*)(void *, void *, uint32_t, uint64_t, const char *))regist)(NULL, NULL, 0, 0, "OrbiSkate");
    rs_log("OrbiSkate: music service: JsEx RegistEventCallback(create) -> 0x%x", (unsigned)rc);

    rc = ((int32_t (*)(const char *, const char *))trig)("Internal", "{\"cmd\":0}");
    rs_log("OrbiSkate: music service: JsEx TriggerEventSync(Internal ping) -> 0x%x (0 = Internal_ok, chain works)", (unsigned)rc);

    rc = ((int32_t (*)(const char *, const char *))trig)("Webcore", "{\"ns\":\"sonybgm\",\"func\":3,\"args\":[]}");
    rs_log("OrbiSkate: music service: JsEx TriggerEventSync(Webcore sonybgm pause) -> 0x%x", (unsigned)rc);

    sceKernelUnlink(RS_MCS_MARKER);
}

static void *probe_thread(void *arg) {
    (void)arg;
    // Only MUSIC_PLAYER_SERVICE (0xDD): it loads fine and pulls in libSceMusicCoreServerClientJsEx. CUSTOM_MUSIC_CORE (0xE6) must NOT
    // be loaded: its init makes an IPMI call the game process may not do -> SYSTEM_INTERNAL_SERVICE_CALL_FATAL (console crash,
    // klog 2026-11-11). Same for 0xF8 and the guessed LoadStartModule below, so both are gone.
    rs_log("OrbiSkate: music service: sceSysmoduleLoadModule(MUSIC_PLAYER_SERVICE) -> 0x%x",
           (unsigned)sceSysmoduleLoadModule(ORBIS_SYSMODULE_MUSIC_PLAYER_SERVICE));

    // sceKernelGetModuleList reported 1 module on console (2026-11-11, klog2), so walk the handles instead: they are small ints.
    int loaded = 0;
    int32_t jsex_handle = -1;
    for (int h = 0; h < 512; h++) {
        OrbisKernelModuleInfo info;
        memset(&info, 0, sizeof(info));
        info.size = sizeof(info);
        if (sceKernelGetModuleInfo((OrbisKernelModule)h, &info) != 0)
            continue;
        loaded++;
        if (!strstr(info.name, "Music"))
            continue;
        rs_log("OrbiSkate: music service: module '%s' handle %d", info.name, h);
        if (strstr(info.name, "JsEx"))
            jsex_handle = h;
        try_symbols(h, info.name);
        // sceMusicPlayerServiceInitialize is not called: it returned 0x812f0003 and the game then froze on the splash, twice
        // (6d0ec40 on 2026-11-11, 0bd9643 on 2026-12-12: neither the probe nor the plugin init logged again).
    }
    rs_log("OrbiSkate: music service: %d modules found by handle, JsEx handle %d", loaded, jsex_handle);
    sceKernelUsleep(30 * 1000000); // after the boot, away from the game's own module loads
    call_music_jsex(jsex_handle);
    rs_log("OrbiSkate: music service: probe done");
    return NULL;
}

int music_service_probe_start(void) {
    if (!cfg_enabled("music_service_probe"))
        return 1;
    return rs_thread_start(probe_thread, NULL, 64 * 1024, "rs_music_probe");
}
