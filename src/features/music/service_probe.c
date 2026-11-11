// SPDX-License-Identifier: GPL-3.0-or-later

// Read-only probe (config key music_service_probe, off by default): can the game process load the system music modules and
// resolve their exports? Nothing is CALLED (the stubs of the OpenOrbis toolchain give names only, no signatures), so the
// music service is not touched. One thread, once, the result in the log. See notes/re/music_ps4_service.md.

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
static void dump_segments(const OrbisKernelModuleInfo *info) {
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
        dump_segments(&info);
    }
    rs_log("OrbiSkate: music service: %d modules found by handle", loaded);
    rs_log("OrbiSkate: music service: probe done");
    return NULL;
}

int music_service_probe_start(void) {
    if (!cfg_enabled("music_service_probe"))
        return 1;
    return rs_thread_start(probe_thread, NULL, 64 * 1024, "rs_music_probe");
}
