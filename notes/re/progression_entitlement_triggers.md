# EntitlementTrigger readiness: connection and save-service natives (Update 1.29)

ReSkate: `Extension/Progression/local_entitlement_trigger_runtime.cpp` (`trigger_online_hook`, `trigger_session_hook`,
`local_entitlement_trigger_graph`), `local_entitlement_trigger_runtime.h` (2 graph keys + 10-u32 layouts),
`addr::profile::trigger_online_contract` (`0x849e70`), `trigger_session_contract` (`0x86cd60`). Inventory entry #8.
Confidence `probable` (static only). IDA ea = offset + `0x400000`.

## Natives

- PC `trigger_online` `0x849e70`: `[backend] → call → cmp dword [rax+0x68], 7; sete`. PS4 plain function `0x256ac10`
  (was not a function in IDA; created): `rdi = [qword_CAA09C8]` (backend_services), `call 0x1ffef10`,
  `cmp dword [rax+0x68], 7; setz`. Bytes `83 78 68 07 0f 94 c0` found 3 times: the plain function and two adapters
  `0x2e0b370` `(ctx, bool **out)` and `0x2e0b3b0` `(bool *out)`, which inline the same test.
- PC `trigger_session` `0x86cd60`: `mov ecx, 0x65e228bd; jmp 0x856ac0`; `0x856ac0` = save service by hash
  (`0x140745f40`), `[+0x178] - 3 <= 1`. PS4 generic native `0x2581620(int hash)`: hash `0x65e228bd` →
  `rs_backend_profile_save`, `0xf1aeb573` → audio; state `[+0x198]` (PS4) in {3,4}. Adapters `0x2e54fc0`
  `(ctx, bool **out, int32 **hash)` and `0x2e550b0` `(int32 *hash, bool *out)` inline it. No PS4 thunk with the hash.
- Native records (RW data): `0xc59db80` `{0, 0x9111aee6/00010008, 0x2a0b370, 0, 0x216ac10, 0x2a0b3b0, 0, type}`,
  `0xc5a38d0` `{0, 0x417eee55/00020008, 0x2a54fc0, 0, 0x2181620, 0x2a550b0, 0, type}` (module offsets as stored).
  Same record shape as the getIsOnlineEnabled adapters patched by `patch_flow` (`global_offline_online_enabled.md`).

## Plugin (`local_triggers=1`, needs `starter_loadout=1` for the expression hooks)

The two adapter slots of each record are replaced (values checked first). The replacements answer true only while the
calling thread runs one of ReSkate's two EntitlementTrigger graphs (key at `resource+0x10`, instance resource match,
layout at `+0x20`), and for the save native only for hash `0x65e228bd`; otherwise they call the original adapter.
The running VM per thread is kept by the expression hooks in a 128-slot table keyed by the thread pointer (`fs:0`).
Open: which adapter the expression VM calls (both are replaced); the plain functions are left as they are.
