// SPDX-License-Identifier: GPL-3.0-or-later
#include "sys.h"
#include "applog.h"
#include "config.h"
#include "dns_block.h"
#include "util.h"

#include <orbis/AppInstUtil.h>
#include <orbis/SystemService.h>
#include <orbis/UserService.h>
#include <orbis/libkernel.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

// ---- GoldHEN SDK call (syscall 500, cmd 2 = jailbreak), same ABI as GoldHEN_Plugins_SDK source/GoldHEN.c ----
extern "C" long ob_syscall(long num, long a1, long a2, long a3, long a4, long a5);
__asm__(".globl ob_syscall\n"
        "ob_syscall:\n"
        "  movq %rdi, %rax\n"
        "  movq %rsi, %rdi\n"
        "  movq %rdx, %rsi\n"
        "  movq %rcx, %rdx\n"
        "  movq %r8, %r10\n"
        "  movq %r9, %r8\n"
        "  syscall\n"
        "  jb 1f\n"
        "  retq\n"
        "1:\n"
        "  movq $-1, %rax\n"
        "  retq\n");

struct JailbreakBackup { // layout of GoldHEN.h struct jailbreak_backup
    uint32_t cr_uid, cr_ruid, cr_rgid, cr_groups;
    uint64_t cr_paid, cr_caps[2];
    void *cr_prison, *fd_cdir, *fd_jdir, *fd_rdir;
};

// ---- BGFT: own declarations, the toolchain's structs have 32-bit sizes where the real ones are 64-bit ----
struct BgftInit { void *heap; size_t heap_size; };
struct BgftParam {
    int user_id, entitlement_type;
    const char *id, *content_url, *content_ex_url, *content_name, *icon_path, *sku_id;
    int option;
    const char *playgo_scenario_id, *release_date, *package_type, *package_sub_type;
    unsigned long package_size;
};
struct BgftProgress {
    unsigned bits;
    int error_result;
    unsigned long length, transferred, length_total, transferred_total;
    unsigned num_index, num_total, rest_sec, rest_sec_total;
    int preparing_percent, local_copy_percent;
};
extern "C" {
int sceBgftServiceInit(BgftInit *);
int sceBgftServiceTerm(void);
int sceBgftServiceIntDownloadRegisterTask(BgftParam *, int *task);
int sceBgftServiceDownloadStartTask(int task);
int sceBgftServiceDownloadStopTask(int task);
int sceBgftServiceDownloadGetProgress(int task, BgftProgress *);
}

namespace sys {

static bool g_appinst = false;

static void load_sprx(const char *path) { sceKernelLoadStartModule(path, 0, nullptr, 0, nullptr, nullptr); }

bool init(std::string &err) {
    JailbreakBackup jb;
    memset(&jb, 0, sizeof jb);
    if (ob_syscall(500, 2, (long)&jb, 0, 0, 0) < 0) {
        err = "GoldHEN not found (jailbreak syscall failed). Load GoldHEN, then start the launcher again.";
        return false;
    }
    load_sprx("/system/common/lib/libSceSystemService.sprx");
    load_sprx("/system/common/lib/libSceAppInstUtil.sprx");
    load_sprx("/system/common/lib/libSceBgft.sprx");
    int r = sceAppInstUtilInitialize();
    g_appinst = (r == 0);
    if (!g_appinst) {
        char b[96];
        snprintf(b, sizeof b, "sceAppInstUtilInitialize failed: 0x%08X", (unsigned)r);
        err = b;
        return false;
    }
    return true;
}

bool app_installed(const char *title_id) {
    if (g_appinst) {
        int32_t flag = 0;
        if (sceAppInstUtilAppExists(title_id, &flag) == 0 && flag)
            return true;
    }
    return util::exists(std::string("/user/app/") + title_id + "/app.pkg");
}

bool launch(const char *title_id, std::string &err) {
    int32_t uid = 0;
    sceUserServiceGetForegroundUser(&uid);
    LncAppParam p;
    memset(&p, 0, sizeof p);
    p.size = sizeof p;
    p.user_id = (uint32_t)uid;
    p.LaunchAppCheck_flag = LaunchApp_SkipSystemUpdate;
    int32_t r = sceLncUtilLaunchApp(title_id, nullptr, &p);
    if (r < 0) {
        char b[96];
        snprintf(b, sizeof b, "Launch failed: 0x%08X", (unsigned)r);
        err = b;
        return false;
    }
    return true;
}

static uint64_t be(const std::string &s, size_t off, int n) {
    uint64_t v = 0;
    for (int i = 0; i < n; i++)
        v = (v << 8) | (uint8_t)s[off + i];
    return v;
}

bool install_pkg(const std::string &url, const std::string &hdr, const char *title_id, const Progress &prog,
                 const Cancel &cancel, std::string &err) {
    // PKG header (layout from Remote PKG Installer pkg.h): magic 0x00, content ID 0x40 (36 chars),
    // content type 0x74, content flags 0x78, package size 0x430, all big-endian.
    if (hdr.size() < 0x1000 || hdr.compare(0, 4, "\x7F" "CNT") != 0) {
        err = "The URL does not point to a PS4 package.";
        return false;
    }
    std::string content_id = hdr.substr(0x40, 36);
    if (content_id.compare(7, 9, title_id) != 0) {
        err = "The package is " + content_id + ", not " + title_id + ".";
        return false;
    }
    const char *type;
    switch (be(hdr, 0x74, 4)) {
    case 0x1A: type = "PS4GD"; break;
    case 0x1B: type = "PS4AC"; break;
    case 0x1C: type = "PS4AL"; break;
    case 0x1E: type = "PS4DP"; break;
    default: err = "Unknown package type."; return false;
    }
    // FIRST/SUBSEQUENT/DELTA/CUMULATIVE patch flags: RPI registers those through the debug call (a merged
    // base+update package carries them).
    bool patch = (be(hdr, 0x78, 4) & (0x00100000u | 0x40000000u | 0x41000000u | 0x60000000u)) != 0;
    static char heap[1 << 20];
    BgftInit init = {heap, sizeof heap};
    int r = sceBgftServiceInit(&init);
    if (r != 0) {
        char b[96];
        snprintf(b, sizeof b, "sceBgftServiceInit failed: 0x%08X", (unsigned)r);
        err = b;
        return false;
    }
    // BGFT refuses a URL that does not end in .pkg ("[BGFT] ERROR: [2239] Not supported extension." in klog):
    // add a dummy query parameter the server ignores.
    // Known limit: when PSN is reachable, BGFT first runs the PSN patch check on the content ID; if PSN offers a
    // PatchGo version, BGFT downloads that retail package instead of content_url (klog "[BGFT] Patch Check ...
    // patchgo : 1"). Clearing PATCHGO in the header served to BGFT does not change it: the check uses PSN data.
    std::string bgft_url = url;
    if (bgft_url.size() < 4 || strcasecmp(bgft_url.c_str() + bgft_url.size() - 4, ".pkg") != 0)
        bgft_url += std::string(bgft_url.find('?') == std::string::npos ? "?" : "&") + "f=" + content_id + ".pkg";
    applog::line("install: %s type=%s flags=0x%08X size=%llu patch=%d url=%s", content_id.c_str(), type,
                 (unsigned)be(hdr, 0x78, 4), (unsigned long long)be(hdr, 0x430, 8), patch, bgft_url.c_str());
    // Same parameters as Remote PKG Installer bgft_download_register_package_task (installer.c).
    std::string name = std::string("OrbiSkate: ") + title_id;
    int32_t uid = 0;
    sceUserServiceGetForegroundUser(&uid);
    BgftParam p;
    memset(&p, 0, sizeof p);
    p.entitlement_type = 5;
    p.user_id = uid;
    p.id = content_id.c_str(); // required with a URL: empty gives "[BGFT] ERROR [fid=1014][126]0 36"
    p.content_url = bgft_url.c_str();
    p.content_name = name.c_str();
    p.icon_path = "";
    p.playgo_scenario_id = "0";
    p.option = 0x10000; // BGFT_TASK_OPTION_DISABLE_CDN_QUERY_PARAM
    p.package_type = type;
    p.package_sub_type = "";
    p.package_size = be(hdr, 0x430, 8);
    int task = -1;
    bool ok = false;
    // Block PSN DNS for the whole install: ShellCore runs the PSN patch check at task prepare and, for this PatchGo
    // title, swaps content_url for the retail 1.30 (notes/re/shellcore_bgft_patch_check.md). With *.playstation.*
    // unresolvable, the check returns "no patch" and BGFT keeps our URL. Restored when this scope ends.
    dns_block::Guard dns;
    // RegisterTask and DebugDownloadRegisterPkg both ran the PSN patch check (see above); RegisterTaskByStorageEx
    // refuses a URL (0x8099006A). The guard in the loop stops a task that is not our package.
    r = sceBgftServiceIntDownloadRegisterTask(&p, &task);
    applog::line("install: register (normal) = 0x%08X task=%d", (unsigned)r, task);
    if ((unsigned)r == 0x80990088u || (unsigned)r == 0x80990015u || (unsigned)r == 0x80990086u) {
        err = "This game is already installing or already present; check the notifications.";
    } else if (r != 0) {
        char b[96];
        snprintf(b, sizeof b, "Register task failed: 0x%08X", (unsigned)r);
        err = b;
    } else if ((r = sceBgftServiceDownloadStartTask(task)) != 0) {
        char b[96];
        snprintf(b, sizeof b, "Start task failed: 0x%08X", (unsigned)r);
        err = b;
    } else {
        for (;;) {
            if (cancel) {
                sceBgftServiceDownloadStopTask(task);
                err = "Cancelled.";
                break;
            }
            BgftProgress bp;
            memset(&bp, 0, sizeof bp);
            if (sceBgftServiceDownloadGetProgress(task, &bp) == 0) {
                // Guard: a length other than our package's size means BGFT is downloading something else.
                if (bp.length > 0 && bp.length != p.package_size) {
                    sceBgftServiceDownloadStopTask(task);
                    applog::line("install: BGFT length %llu != package size %llu, stopped",
                                 (unsigned long long)bp.length, (unsigned long long)p.package_size);
                    err = "The console is downloading another package than the URL (PSN?); stopped. "
                          "Delete it from the Downloads list.";
                    break;
                }
                if (bp.error_result != 0) {
                    char b[96];
                    snprintf(b, sizeof b, "Install failed: 0x%08X", (unsigned)bp.error_result);
                    err = b;
                    break;
                }
                char m[160];
                if (bp.length > 0 && bp.transferred < bp.length) {
                    snprintf(m, sizeof m, "Downloading and installing %s / %s", util::human_size(bp.transferred).c_str(),
                             util::human_size(bp.length).c_str());
                    prog(m, (float)((double)bp.transferred / (double)bp.length));
                } else {
                    snprintf(m, sizeof m, "Installing... %d%%", bp.preparing_percent);
                    prog(m, bp.preparing_percent > 0 ? bp.preparing_percent / 100.0f : -1.0f);
                }
                // app.pkg shows up as soon as the copy starts: done only once BGFT has copied every byte.
                if (bp.length > 0 && bp.transferred >= bp.length && app_installed(title_id)) {
                    ok = true;
                    break;
                }
            }
            sceKernelSleep(1);
        }
    }
    sceBgftServiceTerm();
    applog::line("install: %s", ok ? "done" : err.c_str());
    return ok;
}

void quit() { sceSystemServiceLoadExec("exit", nullptr); }

} // namespace sys
