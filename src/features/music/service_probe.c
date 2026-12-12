// SPDX-License-Identifier: GPL-3.0-or-later

// Read-only probe (config key music_service_probe): can the game process load the system music modules, resolve their exports
// and use the read-only calls whose signatures were read in IDA? Nothing that changes the playback is called. One thread, once,
// the result in the log. See notes/re/music_ps4_service.md and notes/re/music_spotify_ps4_app.md.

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

// First guarded calls (disassembly of the dump, notes/re/music_ps4_service.md): both exports are thin wrappers over a singleton and
// return error codes (0x812f0001 = not initialised, 0x812f0004 = null out) instead of crashing. Initialize() takes no argument.
// Each call is logged BEFORE it runs, so a crash is attributable. The out buffer is oversized and zeroed: its layout is unknown.
static void call_player_service(int32_t handle) {
    void *init = NULL, *status = NULL;
    sceKernelDlsym(handle, "sceMusicPlayerServiceInitialize", &init);
    sceKernelDlsym(handle, "sceMusicPlayerServiceGetCurrentPlayStatus", &status);
    if (!init || !status)
        return;
    rs_log("OrbiSkate: music service: calling sceMusicPlayerServiceInitialize()");
    int32_t rc = ((int32_t (*)(void))init)();
    rs_log("OrbiSkate: music service: Initialize -> 0x%x", (unsigned)rc);
    // Initialize's 0x812f0003 = the one-time client creation (fcb30) returned non-zero; it keeps that return value at obj+4, obj at
    // module_base+0x30138 (module base = Initialize export - 0x490). Read-only, bytes of Initialize checked first.
    {
        const uint8_t *ip = (const uint8_t *)init;
        if (ip[0] == 0x55 && ip[1] == 0x48 && ip[2] == 0x89 && ip[3] == 0xe5 && ip[4] == 0x41 && ip[5] == 0x57) {
            void *obj = *(void *volatile *)((uintptr_t)init - 0x490 + 0x30138);
            rs_log("OrbiSkate: music service: client object %p, create rc 0x%x", obj, obj ? (unsigned)*(volatile int32_t *)((uintptr_t)obj + 4) : 0u);
        } else {
            rs_log("OrbiSkate: music service: Initialize prologue differs, client object not read");
        }
    }
    static uint8_t buf[4096];
    memset(buf, 0, sizeof(buf));
    rs_log("OrbiSkate: music service: calling GetCurrentPlayStatus(buf)");
    rc = ((int32_t (*)(void *))status)(buf);
    rs_log("OrbiSkate: music service: GetCurrentPlayStatus -> 0x%x", (unsigned)rc);
    for (int r = 0; r < 8; r++) {
        const uint8_t *b = buf + r * 32;
        rs_log("OrbiSkate: music service: out+%03x: %02x%02x%02x%02x %02x%02x%02x%02x %02x%02x%02x%02x %02x%02x%02x%02x %02x%02x%02x%02x %02x%02x%02x%02x %02x%02x%02x%02x %02x%02x%02x%02x",
               r * 32, b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7], b[8], b[9], b[10], b[11], b[12], b[13], b[14], b[15], b[16], b[17],
               b[18], b[19], b[20], b[21], b[22], b[23], b[24], b[25], b[26], b[27], b[28], b[29], b[30], b[31]);
    }
}

static void log_hex(const char *what, const uint8_t *b, size_t n) {
    for (size_t off = 0; off < n; off += 32) {
        char line[3 * 32 + 1];
        size_t len = 0;
        for (size_t i = off; i < n && i < off + 32; i++)
            len += (size_t)snprintf(line + len, sizeof(line) - len, "%02x ", b[i]);
        line[len] = 0;
        rs_log("OrbiSkate: music service: %s+%03zx: %s", what, off, line);
    }
}

#define RS_MCS_MARKER "/data/OrbiSkate/probe/music_core_server.started"

// Route A of notes/re/music_spotify_ps4_app.md: the system's client of the SceMusicCoreServer IPMI server, read-only calls only.
// Sizes from libSceMusicCoreServerClient.sprx (FW 11.50, IDA): GetCoreInfo 72 bytes (method 0x110016), GetPlayStatus 112 (0x110005),
// GetSpTrackInfo 386 = 3 x char[128] + 2 flag bytes (0x110017). Initialize calls sceLncUtilInitialize, a system service a game
// process may not be allowed to use (same family as the CUSTOM_MUSIC_CORE kill): the marker is written before the load and removed
// after Initialize, so a run that dies or hangs there is not repeated at the next boot.
static void call_core_server_client(void) {
    int32_t fd = sceKernelOpen(RS_MCS_MARKER, 0 /* O_RDONLY */, 0);
    if (fd >= 0) {
        sceKernelClose(fd);
        rs_log("OrbiSkate: music service: %s exists, the last load or Initialize did not return: core server client skipped", RS_MCS_MARKER);
        return;
    }
    sceKernelMkdir("/data/OrbiSkate/probe", 0777);
    fd = sceKernelOpen(RS_MCS_MARKER, RS_O_WRONLY | RS_O_CREAT | RS_O_TRUNC, 0666);
    if (fd >= 0)
        sceKernelClose(fd);
    // The run of 2026-12-12 froze on the splash: "libSceMusicCoreServerClient.sprx" and "/system/common/lib/..." both gave
    // 0x80020002 during the boot, then neither the probe nor the plugin init logged again. The game sees the system libs under its
    // sandbox word (FTP: /mnt/sandbox/CUSA37423_000/x2P5F5lnP1/common/lib/libSceMusicCoreServerClient.sprx).
    char path[128];
    snprintf(path, sizeof(path), "/%s/common/lib/libSceMusicCoreServerClient.sprx", sceKernelGetFsSandboxRandomWord());
    rs_log("OrbiSkate: music service: LoadStartModule('%s')", path);
    int32_t h = (int32_t)sceKernelLoadStartModule(path, 0, NULL, 0, NULL, NULL);
    rs_log("OrbiSkate: music service: LoadStartModule -> 0x%x", (unsigned)h);
    void *init = NULL, *core = NULL, *status = NULL, *track = NULL;
    if (h <= 0 || sceKernelDlsym(h, "sceMusicCoreServerInitialize", &init) || sceKernelDlsym(h, "sceMusicCoreServerGetCoreInfo", &core) ||
        sceKernelDlsym(h, "sceMusicCoreServerGetPlayStatus", &status) || sceKernelDlsym(h, "sceMusicCoreServerGetSpTrackInfo", &track)) {
        sceKernelUnlink(RS_MCS_MARKER);
        return;
    }

    rs_log("OrbiSkate: music service: calling sceMusicCoreServerInitialize()");
    int32_t rc = ((int32_t (*)(void))init)();
    sceKernelUnlink(RS_MCS_MARKER);
    rs_log("OrbiSkate: music service: sceMusicCoreServerInitialize -> 0x%x", (unsigned)rc);
    if (rc != 0)
        return;

    static uint8_t buf[512];
    memset(buf, 0, sizeof(buf));
    rc = ((int32_t (*)(void *))core)(buf);
    rs_log("OrbiSkate: music service: GetCoreInfo -> 0x%x", (unsigned)rc);
    log_hex("core", buf, 72);
    memset(buf, 0, sizeof(buf));
    rc = ((int32_t (*)(void *))status)(buf);
    rs_log("OrbiSkate: music service: GetPlayStatus -> 0x%x", (unsigned)rc);
    log_hex("status", buf, 112);
    memset(buf, 0, sizeof(buf));
    rc = ((int32_t (*)(void *))track)(buf);
    rs_log("OrbiSkate: music service: GetSpTrackInfo -> 0x%x: '%.127s' '%.127s' '%.127s' flags %u %u", (unsigned)rc, (char *)buf,
           (char *)buf + 128, (char *)buf + 256, buf[384], buf[385]);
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
        try_symbols(h, info.name);
        if (strstr(info.name, "MusicPlayerService"))
            call_player_service(h);
    }
    rs_log("OrbiSkate: music service: %d modules found by handle", loaded);
    sceKernelUsleep(30 * 1000000); // the core server client after the boot, away from the game's own module loads
    call_core_server_client();
    rs_log("OrbiSkate: music service: probe done");
    return NULL;
}

int music_service_probe_start(void) {
    if (!cfg_enabled("music_service_probe"))
        return 1;
    return rs_thread_start(probe_thread, NULL, 64 * 1024, "rs_music_probe");
}
