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

static void *probe_thread(void *arg) {
    (void)arg;
    static const struct {
        int id;
        const char *name;
    } mods[] = {{ORBIS_SYSMODULE_MUSIC_PLAYER_SERVICE, "MUSIC_PLAYER_SERVICE"},
                {ORBIS_SYSMODULE_CUSTOM_MUSIC_CORE, "CUSTOM_MUSIC_CORE"},
                {ORBIS_SYSMODULE_CUSTOM_MUSIC_SERVICE, "CUSTOM_MUSIC_SERVICE"}};
    for (size_t i = 0; i < sizeof(mods) / sizeof(mods[0]); i++)
        rs_log("OrbiSkate: music service: sceSysmoduleLoadModule(%s) -> 0x%x", mods[i].name,
               (unsigned)sceSysmoduleLoadModule((enum OrbisSysModule)mods[i].id));

    OrbisKernelModule handles[256];
    size_t count = 0;
    if (sceKernelGetModuleList(handles, sizeof(handles) / sizeof(handles[0]), &count) != 0) {
        rs_log("OrbiSkate: music service: sceKernelGetModuleList failed");
        return NULL;
    }
    rs_log("OrbiSkate: music service: %zu modules in the list", count);
    for (size_t i = 0; i < count; i++) {
        OrbisKernelModuleInfo info;
        memset(&info, 0, sizeof(info));
        info.size = sizeof(info);
        if (sceKernelGetModuleInfo(handles[i], &info) != 0 || !strstr(info.name, "Music"))
            continue;
        rs_log("OrbiSkate: music service: module '%s' handle %d", info.name, (int)handles[i]);
        try_symbols(handles[i], info.name);
    }
    // MusicCoreServerClient has no sysmodule id in the header: by name, as overlay.c does for GnmDriver. The name is a guess.
    int32_t h = (int32_t)sceKernelLoadStartModule("libSceMusicCoreServerClient.sprx", 0, NULL, 0, NULL, NULL);
    rs_log("OrbiSkate: music service: LoadStartModule(libSceMusicCoreServerClient.sprx) -> %d (0x%x)", h, (unsigned)h);
    if (h > 0)
        try_symbols(h, "MusicCoreServerClient");
    rs_log("OrbiSkate: music service: probe done");
    return NULL;
}

int music_service_probe_start(void) {
    if (!cfg_enabled("music_service_probe"))
        return 1;
    return rs_thread_start(probe_thread, NULL, 64 * 1024, "rs_music_probe");
}
