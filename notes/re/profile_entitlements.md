# profile has_entitlement / entitlements_ready

- Reference: `addr::profile::has_entitlement_contract` (PC RVA `0x806f10`), `addr::profile::entitlements_ready_contract`
  (PC RVA `0x807090`).
- ReSkate: `Extension/Profile/local_profile_runtime.cpp` (`has_entitlement_hook`, `entitlements_ready_hook`).
- Method: PC callers → Flow reflection records → same GUID on PS4 → PS4 natives. See the record layout in
  `global_offline_online_enabled.md`.

## The entitlement manager (common to both)

PC accessor: `ctx = context_lookup(0xbf0f9789)`; `sys = *ctx + [0x147229d30]` (`0x145940900`);
present if `byte [sys+0x238]`. PS4 inlines the same: map search for `0xbf0f9789` in `0x0d10d4f8`,
`sys = [node+0x28] + [0x0d168dd0]`, present if `byte [sys+0x238]` (**same offset**).
PS4 entitlement-manager system offset global: **`0x0d168dd0`** (66 users in text).

## has_entitlement — `rs_has_entitlement` @ `0x02ef52c0` — confidence `sûr`

- First 16 bytes: `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 83 ec` (44 359 hits). Unique from 24 bytes:
  take ≥ 24 bytes from the raw file before hooking.
- System V: `rdi` = manager, `rsi` = wrapper (`[rsi]` = C string id). PC: `rcx`, `rdx`.
- Proof:
  - Called by Flow native `hasEntitlement` (`rs_flow_has_entitlement` `0x02f353b0`, GUID
    `481c582d 963eb34b a9442c9729052f60` = PC native `0x140838990`, which calls PC `0x140806f10`).
  - Body: `strlen` then MurmurHash3 x64_128 (constants `0x87c37b91114253d5`, `0x4cf5ad432745937f`,
    `0x52dce729`): the 128-bit key that PC computes in `0x140d39670`. Then binary search on
    `[mgr+0x1e0, mgr+0x1e8)` with `sar 4` (16-byte entries): **same offsets as PC**.
  - 4 direct callers: `0x02ac9266` (`rs_setting_gated_has_entitlement`), `0x02f35464` (Flow native),
    `0x036ef2e4`, `0x036ef3d4` (Flow adapters). PC has 2 direct callers + adapters.
- Hookable as a real function on PS4 (ReSkate behavior: answer from the saved profile, else native).

## entitlements_ready — inlined everywhere — confidence `sûr`

- PC `0x140807090`: `movzx eax, byte [rcx+0x220]; ret`.
- PS4: **no function**. The read `movzx/cmp byte [mgr+0x220]` (same offset) is inlined at 5 places:

| PS4 address | Container | Instruction |
|---|---|---|
| `0x02ac9256` | `rs_setting_gated_has_entitlement` `0x02ac9180` (= PC `0x1405b30b0`) | `80 bf 20 02 00 00 00` `cmp byte [rdi+0x220],0` |
| `0x02f35541` | `rs_flow_entitlements_ready` `0x02f35490` (= PC native `0x1408389d0`, GUID `7d3100d8 d5203340 9e01ce17e244a65a`) | `movzx eax, byte [rsi+0x220]` |
| near `0x036ef499` | Flow adapter (record `0x0cd84b80`, adapters `0x036ef400` / `0x036ef4e0`) | read `+0x220` |
| near `0x036ef579` | Flow adapter | read `+0x220` |
| near `0x041c0c49` | not identified | read `+0x220` |

- **Every copy reads the same field `mgr+0x220`.** Patching the data is the right approach (see writers below).

### Writers of `mgr+0x220`

| Where | Writes | Evidence |
|---|---|---|
| Manager constructor | `0` | PC `0x1407eaf10`: `mov byte [rbx+0x220],r8b` (r8=0) at `0x1407eb132`, with the zeroing of `+0x1d0..+0x218`. PS4 constructor **not located** (probably vector-zeroed, no byte store). |
| `rs_entitlements_on_response` `0x02f13680` (PC `0x1407f32d0`) | `1` | PS4 `0x02f136b5`: `41 80 bd 20 02 00 00 00 75 08 41 c6 85 20 02 00 00 01` = `cmp byte [r13+0x220],0; jne; mov byte [r13+0x220],1`. Then `[+0x1e8]=[+0x1e0]` (clears the vector) and refills it from the response. Prologue unique at 24 B. |

`rs_entitlements_on_response` is referenced once, by `lea` at `0x02ef4586` in **`rs_entitlements_request` `0x02ef4530`**
(`mgr` in `rdi`). It sends the request only if `[0x0d1a41e8]` (backend_services) and `FUN_02ef4800()` (the service)
are non-null, with `FUN_02f13680` as callback. Callers of the request: `FUN_02f33ec0` (`0x02f33f74`) and two
Flow adapters (`0x036ee2e4`, `0x036ee3c4`). Prologue unique at 32 B.

Scope of the writer search: byte stores at `+0x220` were scanned in the manager code regions (PC `0x1407c0000..0x140840000`:
2 hits, the two above. PS4 `0x02ec0000..0x02f40000`: 1 hit, the on-response one). A whole-text scan filtered on nearby
`+0x1e0/+0x1e8` accesses gives 18 PC / 28 PS4 hits that were **not reviewed one by one**. They use generic registers,
so the base object type is unknown (most are probably other structures with the same offset). To close this: check those
28 PS4 hits for an entitlement-manager base (system offset `0x0d168dd0`, or `this` inside a manager method).

**Conclusion:** forcing `mgr+0x220 = 1` holds, provided it is written **after** the manager is constructed.
Neutralizing the writer is not needed (it only writes 1). Offline, a late response cannot arrive.
Recommended single point: hook `rs_entitlements_request` (`0x02ef4530`). Offline: set `[rdi+0x220]=1` and do not
send. This is equivalent to the server answering with an empty list. `has_entitlement` stays hooked to answer
from the saved profile. Confidence: `probable` (the 28 unreviewed hits remain). Console test needed.

## rs_setting_gated_has_entitlement — `0x02ac9180` — confidence `sûr`

PC `0x1405b30b0`: `s = settings_lookup(...); if (!s[0x2e]) return 1; mgr = ...; return ready(mgr) && has(mgr, s+0x20)`.
PS4 `0x02ac9180`: identical structure (`cmp byte [rbx+0x2e],0`, `+0x220` test, `rs_has_entitlement(mgr, rbx+0x20)`).
First 16 bytes `55 48 89 e5 41 56 53 48 83 ec 20 4c 8b 35 6e 1e` (unique).

## Version notes (0.32.2 PC vs 1.25 PS4)

Offsets `+0x1e0/+0x1e8/+0x220/+0x238` are unchanged. The `entitlements_ready` function disappeared by
inlining, not because of the version.

## Port: `local_entitlements=1` (2026-10-10, not tested)

ReSkate `entitlements_ready_hook` returns true once the local profile is active (readiness, not ownership; unknown ids still
use the native lookup). PS4 equivalent: the client tick (game thread), once the manager is present (`+0x238 == 1`) and not
ready, writes `mgr+0x220 = 1` once, the value `rs_entitlements_on_response` would write. Manager = `[client+8] + [0x0d168dd0]`
(same reading as the state 9 probe, which logged present 1 / ready 0 in runs 434 and 437). `has_entitlement` is not hooked
yet (native lookup on an empty list: every id unowned). The request (`rs_entitlements_request` `0x02ef4530`) is not hooked:
the console is offline, no response can arrive.

## Run 440 (artifact CI 440, commit a007698, `local_entitlements=1`) — console log

Read in the log: +4548 ms (client state 0, before the splash) `local_entitlements: manager 0x102e458370, +0x220 set to 1`;
level request at +20731 ms; state 13 at +53591 ms; +60040 ms profile: entitlements present 1 **ready 1**, play events
ready 0, loadout count 0; load screen as before. User report: the panel now stays on "Chargement..." and no longer moves to
"Configuration...".

Deduced: the same manager (`0x102e458370`) lives from boot to the level (not rebuilt per level context in this run). The
"Configuration..." panel seen before is tied to the missing entitlement readiness (exact link not proven).

## Entitlements-ready notification — `rs_cgm_on_entitlements_ready` `0x041c0bb0` (no Ghidra function) — confidence `sûr`

The 5th `+0x220` reader ("not identified" above, `0x041c0c61`) is the function at `0x041c0bb0`. Its only two callers
are the ends of `rs_entitlements_request` (`0x02ef479e`) and `rs_entitlements_on_response` (`0x02f13884`), both as
`rdi = [0x0d1b2348]` (client game manager, `engine::client_game_manager`); `if (rdi) call 0x041c0bb0`. PC: response
`0x1407f3344..0x1407f3353` loads `[0x1471ef898]` and calls **`0x1405a2fc0`** the same way.
Body (objdump): entitlement manager = context(`0xbf0f9789`) + `[0x0d168dd0]` if `+0x238`; if `mgr+0x220 != 0` and
`byte [cgm+0x358] != 0`: `byte [cgm+0x358] = 0`, `0x041b1210([cgm+0x2c0])`, `0x041b5cb0(cgm, &{0,0})`.
`0x041b5cb0` (decompiled) sends a 0x48-byte message `0x3bc1d7e5c67d277b` (`+0x2c = 2`, `+0x40 = [cgm+0x2d8]`) through
`[[ctx + [0x0d2fe418]] + 0x58]->vtable[+0x160]` (same sender as the baseline request in `runtime_client_tick.md`).
Both callers then post an event: `0x05909f10([mgr+0x18], 0x0d18b128, &tmp, &{0x100000000, 0}, 0)`.
Bytes `0x041c0bb0`: `55 48 89 e5 41 56 53 48 83 ec 20 4c 8b 35 3e a4 85 08 48 89 fb 49 8b 06 48 89 45 e8 c7 45 e4 89`
(unique at 20).

Deduced: `cgm+0x358` = "waiting for entitlements". The request runs once at boot and notifies before the plugin sets
`+0x220` (run 440: +4.5 s), so the notification finds `+0x220 == 0` and does nothing; no response ever comes offline,
so the client game manager never sends its message. On PC ReSkate's `entitlements_ready_hook` answers true from the start,
so the request's own notification goes through.

## Port: `notify_entitlements=1` (2026-10-10, not tested)

Client tick (game thread): when the entitlement manager is ready (`+0x220 == 1`) and `byte [cgm+0x358] == 1`, check the
32 bytes of `0x041c0bb0` and call it with `rdi = cgm`, as the request/response do. Logged before/after. The event post
`0x05909f10` is not reproduced yet (to add if the message alone does not release the panel).

## Run 446 (artifact CI 446, commit f7381b5, `notify_entitlements=1`) — console log

Read in the log: site `cgm_on_entitlements_ready` `bytes OK (32)`; entitlements `+0x220` set at +4566 ms; BAM state 13 at
+52938 ms; **no `notify_entitlements` line** until the watcher stopped (+600387 ms); profile and load screen as before.
User report: still "Chargement...".

Deduced: the condition never held, so `cgm+0x358` was not 1 (or the global was null) in this run: the client game manager
was not waiting for entitlements. Writers of `+0x358` in the eboot: `0x041b2b81` (ctor, 0), `0x041bec09` (0),
`0x041c0c73` (0, the notification), and one `= 1` at `0x041d4b1e`, after a lookup in a sorted table (16-byte keys) in a
function not identified. Not the blocker.

## Update 1.29: `rs_has_entitlement` — IDA `0x24e8af0`, offset `0x20e8af0` — confidence `probable`

- First 32 bytes: `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 83 ec 28 48 8b 05 28 cf d5 09 48 89 7d b8 48 8b 00 48`
  (site `has_entitlement` in `src/build/ps4-1.29/addr.h`); 17-byte prologue without RIP use, then the stack guard load.
- Found from the ready byte: `sub_24E8AF0` is the only call after an `+0x220` test (`80 bf 20 02 00 00 00` family) with
  this shape. Decompile: `(manager *a1, char **a2)`, murmur3-128 of `*a2` (`0x87C37B91114253D5`, `0x4CF5AD432745937F`),
  binary search of the 16-byte hashes in `a1[60]..a1[61]` (= `+0x1e0/+0x1e8`, the vector `rs_entitlements_on_response`
  refills): the 1.25 `rs_has_entitlement` (same offsets, entitlements stored as 128-bit hashes).
- Callers: `0x205de96`, `0x25466a4`, `0x2d8cf94`, `0x2d8d084`.
- Hooked by `local_entitlements=1` (`src/features/profile/entitlements.c`): a saved entitlement (table `entitlements`)
  answers, else the native lookup (null manager: false, as ReSkate).
