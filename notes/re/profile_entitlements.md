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

- **Every copy reads the same field `mgr+0x220`.** Proposal: patch the **data** (set the byte to 1 once the manager
  exists and the local profile is loaded) instead of 5 sites. ReSkate returns true exactly when the local
  profile is active. Risk: native code may write the field back to 0. Its writers are not identified yet:
  a generic scan finds 96 byte stores at `+0x220`, too broad. Find the manager's own methods first.
  Fallback: patch the 5 reads.

## rs_setting_gated_has_entitlement — `0x02ac9180` — confidence `sûr`

PC `0x1405b30b0`: `s = settings_lookup(...); if (!s[0x2e]) return 1; mgr = ...; return ready(mgr) && has(mgr, s+0x20)`.
PS4 `0x02ac9180`: identical structure (`cmp byte [rbx+0x2e],0`, `+0x220` test, `rs_has_entitlement(mgr, rbx+0x20)`).
First 16 bytes `55 48 89 e5 41 56 53 48 83 ec 20 4c 8b 35 6e 1e` (unique).

## Version notes (0.32.2 PC vs 1.25 PS4)

Offsets `+0x1e0/+0x1e8/+0x220/+0x238` are unchanged. The `entitlements_ready` function disappeared by
inlining, not because of the version.
