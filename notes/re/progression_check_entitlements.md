# progression check_entitlements (CheckUsersEntitlements)

- Reference: `addr::engine::check_entitlements` = `addr::entitlement_trace::check_entitlements` =
  `addr::fixed_stop_entitlement::check_entitlements` (PC RVA `0x774340`).
  Related: `entitlement_trace::request_builder` (`0x3912d0`), `continuation_callback` (`0x76f7f0`),
  `result_reducer` (`0x76d900`).
- ReSkate: `Extension/Progression/entitlement_request_hook.cpp` (owns the detour),
  `Extension/Progression/fixed_stop_entitlement_provider.cpp` (local answer).

## rs_check_entitlements — `0x02dcf2c0` — confidence `validé console` (presence of the 32 bytes in memory)

Console test A (2026-10-09, backported 1.25 on FW 11.50, user log): the 32 bytes below were found in memory at
module base `0x400000` + `0x1dcf2c0`. Validates the address and the bytes only, not the function's behavior.
See `00_first_console_test.md`.

Renamed from `FUN_02dcf2c0` in Ghidra, with a comment.

- First 16 bytes: `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 81 ec`
  (generic prologue, **25 470 hits**: never use it alone as a signature).
- First 32 bytes (unique in text): `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 81 ec 08 01 00 00 4c 8b 35 25 bd c4 09 49 89 fc 4c 8d`
- Checked: Ghidra disassembly `SUB RSP,0x108` matches bytes `48 81 ec 08 01 00 00`.
- Signature (decompile): `ulong *FUN_02dcf2c0(ulong *out, long *param_2, ulong *param_3)`.
  It returns through `out` (System V: `rdi` = hidden return / future).

Proof:
- Error strings in order: `"No Client Game Manager"`, `"No current game group"`, `"No Client Prototype"`,
  `"No DingoAmpProgression"`. The PC entry reads the client game manager pointer
  (`fixed_stop_entitlement` "Pointer to the client game manager") and enumerates the current group's
  members' eIDs (`group_enumeration`, "reads group +0x88/+0x90").
- It calls the CheckUsersEntitlements RPC client `0x03e25230` (call at decompile line ≈387) and returns
  a future, consistent with PC "Promise capture inside check_entitlements".
- Callers seen in PS4: none checked yet (to do before hooking).

### Upgrade to `sûr` (PC binary `Skate.exe` sha256 = supported build, disassembled with objdump)

Side by side, PC `0x140774340` vs PS4 `0x02dcf2c0`:

| Step | PC | PS4 |
|---|---|---|
| client game manager global | `[0x1471ef898]` (`engine::client_game_manager`) | `[0x0d1b2348]` |
| null → error | `"No Client Game Manager"`, code `0xc5365a61` | same string, same code `0xc5365a61` |
| current group | `[mgr+0x70]` | `[mgr+0x68]` (**offset differs**) |
| null → error | `"No current game group"`, code `0xd5e8a544` | same string, same code `0xd5e8a544` |
| backend services | `[0x1471e17e0]` (`engine::backend_services`) null → `"No Client Prototype"` | `[0x0d1a41e8]` null → `"No Client Prototype"` |
| progression | lookup `"progression_manager"` in backend `+0x470..+0x490`, else `"No DingoAmpProgression"` | `FUN_02dcfed0()`, else `"No DingoAmpProgression"` (**different lookup**) |
| eID loop (`fixed_stop_entitlement::group_enumeration` PC `0x77458f`) | `[group+0x88]..[group+0x90]`, stride 0x10, member `[+8]`, null skipped | identical: `+0x88/+0x90`, stride 0x10, member `[+8]`, null skipped |
| request builder | `call 0x1403912d0` (`entitlement_trace::request_builder`) | `call 0x03e25230` |

Version differences 0.32.2 vs 1.25: group offset `+0x70`→`+0x68` and the progression-manager lookup.
Any port of `fixed_stop_entitlement` must re-derive these offsets and not reuse PC values.

By-product: **PS4 `engine::backend_services` = `0x0d1a41e8`** (`validé console` 2026-10-09, see `00_first_console_test.md`; was `sûr`), used in `global_offline_online_enabled.md`.

## rs_progression_check_users_entitlements_rpc — `0x03e25230` — confidence `sûr` (as `entitlement_trace::request_builder`)

- First 16 bytes: `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 81 ec`
- First 32 bytes (unique): `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 81 ec f8 01 00 00 4c 8b 35 b5 5d bf 08 48 89 f3 49 89`
- Proof that it is the CheckUsersEntitlements RPC client (sure): `"Failed to get progression service"`,
  `"Missing eIds in request"`, `"Missing entitlements in request"` (string `0x0ae9656e`, xref `0x03e25608`).
  It builds `dingo.services.progression.game.v1.CheckUsersEntitlementsRequest` and calls the service vtable `+0x50`.
- Callers: `rs_check_entitlements` (`0x02dcfd02`) and `FUN_02fd7130` (`0x02fdb51f`).
- Upgrade to `sûr`: PC `0x1403912d0` (`entitlement_trace::request_builder`) references the same strings,
  in the same order: `"dingo::services::progression::game::v1::ProgressionService"`,
  `"Failed to get progression service"`, `"Missing eIds in request"`, `"Missing entitlements in request"`.
  It is called from `check_entitlements` exactly like PS4 `0x03e25230` from `0x02dcf2c0`.

## rs_progression_check_users_entitlements_on_response — `0x03e27ca0` — confidence `probable` (as PC RPC response handler `0x14038f6f0`, **not** `continuation_callback`)

- First 16 bytes: `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 81 ec`
- First 32 bytes (unique): `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 81 ec d8 01 00 00 48 8b 05 45 33 bf 08 48 8b 00 48 89`
- Proof: references `"Error occurred checking users entitlements. Response is null."` (`0x0ae966c1`, xref `0x03e27e23`).
  It is stored as a functor by `0x03e25230` (`local_190 = FUN_03e27ca0`).
- On PC this unique string (`0x146075ad0`) has a single xref `0x14038f756`, in `0x14038f6f0`. That function is called only
  from `0x14039125a`, inside the lambda `0x140391210` that the request builder `0x1403912d0` references. Same chain as PS4.
  So it is the RPC-layer response handler. ReSkate's `entitlement_trace::continuation_callback` (`0x76f7f0`, next to the
  entry) is a **different, game-level** callback, still to find on PS4 (likely via the PS4 caller chain of `0x02dcf2c0`).
- Not `sûr`: on PS4 the handler is passed directly by the builder (no intermediate lambda seen). That may be inlining.

## Update 1.29: `rs_check_users_entitlements` — IDA `0x23b8950`, offset `0x1fb8950` — confidence `probable`

The `0x01fb6930` "detection signature" of `addr.h` (IDA `0x23b6930`) is **not** this function on 1.29: it takes a game id
(`"Invalid game id"`). The CheckUsersEntitlements entry is `sub_23B8950(u64 *out, char ***ids, Delegate **callback)`:

- strings `"No Client Game Manager"` (`[0xca27638]` = `ADDR_CLIENT_GAME_MANAGER`), `"No current game group"`
  (`group = [cgm + 0x68]`, as 1.25), `"No Client Prototype"` (`[0xcaa09c8]` backend services), `"No DingoAmpProgression"`;
  then it calls the RPC builder `sub_35048A0` (`"Missing entitlements in request"`).
- requested ids: `*ids` is a CString array (count `u32 [-4] & 0x7fffffff`).
- members: `[group+0x88 .. +0x90)`, stride 16, member `[+8]`, eID = `sub_16FF570(member, "eid")` (returns `const char *`,
  `strlen` on it at `0x23b8cb9`): site `group_member_value`. PC uses `eid_key(0)` + `find_member_eid`; 1.29 passes the key
  string directly (version difference).
- error path (each `"No …"`): `rs_error_construct(&err, code, msg)`, then the delegate `**callback`: fast function `+64`
  when byte `+104` is 0, called `(&err, &result)`; else slow function `+48` called `(&data_ref, &zero, {&err, &result})`
  with `data = [+56]`. `result = {qword_A72B030 (ADDR_EMPTY_ARRAY), 0, 0}` (16 bytes), destroyed afterwards by the caller
  (elements `sub_23BF540`, 32 bytes each, then the 8-byte array header): the callback copies. `*out = 0`.
  This is PC `complete_promise` (`mov rdx,[rcx]; mov rax,[rdx]; mov r9,[rax+0x40]; cmp byte [rax+0x68],0`) inlined.
- element destructor `sub_23BF540` (site `entitlement_result_destroy`): frees the CString array at `+0x10` and the strings
  through the heap lookup `sub_16C9110` / `sub_16D5B60`, as PC `NativeResultElement` (`+0` successful ids, `+8` eID,
  `+0x10` failed ids, `+0x18` owned).
- Prologue: 20 bytes without RIP use (`55 48 89 e5 41 57 41 56 41 55 41 54 53 48 81 ec 08 01 00 00`).

`local_bus_stops=1` (`src/features/progression/bus_stops.c`) answers a request made only of owned bus-stop entitlements
(table `entitlements`) with every member owning them, as ReSkate's fixed-stop provider; anything else goes to the game.

## Granting bus stops (no overlay on PS4)

`unlock_bus_stops=1` (client tick, once the save database is loaded) applies ReSkate's `Store::set_bus_stop_state(N, 2)`
to every authored stop (1-50, 63-68): `unlock_busstop_NNN` and `unlock_busstop_NNN_collect` owned, play event
`Collect_BusStop_NNN` counted at least once. No new address. Stops saved during a session show after the next level load.
