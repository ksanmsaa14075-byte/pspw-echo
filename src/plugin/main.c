#define attr_public __attribute__((visibility("default")))
#define attr_entry __attribute__((force_align_arg_pointer))

#include "core/common.h"
#include "core/version.h"
#include "plugin/notify.h"

attr_public const char *g_pluginName = "pspw-echo";
attr_public const char *g_pluginDesc = "Echo ESP";
attr_public const char *g_pluginAuth = "pspw";
attr_public uint32_t g_pluginVersion = 0x01000000;

// عناوين Echo (PC - تحتاج تعديل لـ PS4)
#define GWORLD_OFFSET        0x4CA8F40
#define OWNING_GAME_INSTANCE 0x0190
#define LOCAL_PLAYERS        0x0038
#define PLAYER_CONTROLLER    0x0030
#define ACKNOWLEDGED_PAWN    0x0388
#define ROOT_COMPONENT       0x0158
#define RELATIVE_LOCATION    0x015C

static uint64_t read_ptr_echo(uint64_t addr) {
    uint64_t val = 0;
    if (!read_u64((uintptr_t)addr, &val)) return 0;
    return val;
}

static float read_float_echo(uint64_t addr) {
    float val = 0.0f;
    uint64_t raw64 = 0;
    if (!read_u64((uintptr_t)addr, &raw64)) return 0.0f;
    uint32_t raw = (uint32_t)(raw64 & 0xFFFFFFFFULL);
    memcpy(&val, &raw, 4);
    return val;
}

static void print_echo_pos(void) {
    uint64_t base = (uint64_t)g_base;
    uint64_t gworld = read_ptr_echo(base + GWORLD_OFFSET);
    rs_log("[Echo] GWorld = 0x%lx", gworld);
    if (!gworld) return;

    uint64_t gi = read_ptr_echo(gworld + OWNING_GAME_INSTANCE);
    uint64_t lp = read_ptr_echo(gi + LOCAL_PLAYERS);
    uint64_t pc = read_ptr_echo(lp + PLAYER_CONTROLLER);
    uint64_t pawn = read_ptr_echo(pc + ACKNOWLEDGED_PAWN);
    uint64_t rc = read_ptr_echo(pawn + ROOT_COMPONENT);
    if (!rc) return;

    float x = read_float_echo(rc + RELATIVE_LOCATION);
    float y = read_float_echo(rc + RELATIVE_LOCATION + 4);
    float z = read_float_echo(rc + RELATIVE_LOCATION + 8);
    rs_log("[Echo] Pos: X=%.2f Y=%.2f Z=%.2f", x, y, z);
}

static volatile int g_plugin_inited = 0;

static int32_t do_plugin_init(void) {
    if (__sync_lock_test_and_set(&g_plugin_inited, 1))
        return 0;

    rs_log_reset();
    rs_log("pspw-echo loaded, built %s %s", __DATE__, __TIME__);

    if (!find_main_module()) {
        rs_log("main module not found");
        return 0;
    }
    rs_log("base = 0x%lx", (unsigned long)g_base);

    print_echo_pos();
    return 0;
}

int32_t attr_public attr_entry plugin_load(int32_t argc, const char *argv[]) {
    return do_plugin_init();
}

int32_t attr_public attr_entry plugin_start(int32_t argc, const char *argv[]) {
    return do_plugin_init();
}

int32_t attr_public module_start(int64_t argc, const void *args) { return 0; }
int32_t attr_public plugin_unload(int32_t argc, const char *argv[]) { return 0; }
int32_t attr_public plugin_stop(int32_t argc, const char *argv[]) { return 0; }
int32_t attr_public module_stop(int64_t argc, const void *args) { return 0; }
