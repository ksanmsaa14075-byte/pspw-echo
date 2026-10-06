# progression check_entitlements (CheckUsersEntitlements)

- Reference: `addr::engine::check_entitlements` = `addr::entitlement_trace::check_entitlements` =
  `addr::fixed_stop_entitlement::check_entitlements` (PC RVA `0x774340`).
  Related: `entitlement_trace::request_builder` (`0x3912d0`), `continuation_callback` (`0x76f7f0`),
  `result_reducer` (`0x76d900`).
- ReSkate: `Extension/Progression/entitlement_request_hook.cpp` (owns the detour),
  `Extension/Progression/fixed_stop_entitlement_provider.cpp` (local answer).

## rs_check_entitlements — `0x02dcf2c0` — confidence `probable`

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

Missing for `sûr`: map the PC promise-capture / builder-call / group-enumeration offsets onto this body,
and check the struct offsets (group `+0x88/+0x90` on PC) in the PS4 decompile.

## rs_progression_check_users_entitlements_rpc — `0x03e25230` — confidence `à vérifier` (as `request_builder`)

- First 16 bytes: `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 81 ec`
- First 32 bytes (unique): `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 81 ec f8 01 00 00 4c 8b 35 b5 5d bf 08 48 89 f3 49 89`
- Proof that it is the CheckUsersEntitlements RPC client (sure): `"Failed to get progression service"`,
  `"Missing eIds in request"`, `"Missing entitlements in request"` (string `0x0ae9656e`, xref `0x03e25608`).
  It builds `dingo.services.progression.game.v1.CheckUsersEntitlementsRequest` and calls the service vtable `+0x50`.
- Callers: `rs_check_entitlements` (`0x02dcfd02`) and `FUN_02fd7130` (`0x02fdb51f`).
- Why only `à vérifier`: on PC the "request builder" and this RPC layer may be split differently.

## rs_progression_check_users_entitlements_on_response — `0x03e27ca0` — confidence `à vérifier` (as `continuation_callback`)

- First 16 bytes: `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 81 ec`
- First 32 bytes (unique): `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 81 ec d8 01 00 00 48 8b 05 45 33 bf 08 48 8b 00 48 89`
- Proof: references `"Error occurred checking users entitlements. Response is null."` (`0x0ae966c1`, xref `0x03e27e23`).
  It is stored as a functor by `0x03e25230` (`local_190 = FUN_03e27ca0`).
- Why only `à vérifier`: on PC the continuation (`0x76f7f0`) sits next to the entry (`0x774340`), not in
  the RPC layer. It may instead match the reducer.
