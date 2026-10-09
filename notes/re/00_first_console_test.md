# First console test (test A): detection only

Date: 2026-10-09. Console FW 11.50 + GoldHEN, backported 1.25 (`work/backport/bp_1150`, see `00_backport_pipeline.md`).
Plugin: `reskate_ps4.prx` from CI run 378 (read-only: no hook, no write to the game). Log pasted by the user:

```
ReSkate PS4 loaded (plugin_load called)
ReSkate PS4: module 0 'eboot.bin' seg0=400000
ReSkate PS4: main module base = 0x400000
ReSkate PS4: build 1.25 détectée (signature OK)
ReSkate PS4: backend_services = 0x0
ReSkate PS4: ReSkate Loaded (notification sent)
```

## Results

- Main module `eboot.bin` is module 0, **base `0x400000`** (segment 0 address). Consistent with the earlier crash:
  runtime `0xa1909f0` - vaddr `0x9d909f0` = `0x400000`.
- `rs_check_entitlements` signature (32 bytes at base + `0x1dcf2c0`) matches in memory: address and bytes
  **`validé console`**.
- `backend_services` read at base + `0xc1a41e8` = `0x0` at `plugin_load`.
  **The plugin is loaded before the `backend_services` singleton is created** (`rs_backend_services_ctor` has not run yet),
  so `0` does not tell whether the offset is right. The offset stays `sûr` (static), not `validé console`.

## Next

Watcher thread (read-only): polls the slot every 500 ms, then reads the object's first word and compares it with the
vtable the constructor stores (`ADDR_BACKEND_SERVICES_VTABLE`, Ghidra `0x0c6248e0`, offset `0xb6248e0`).
Non-null pointer + expected vtable = offset validated. Every read is guarded by `sceKernelQueryMemoryProtection`.
