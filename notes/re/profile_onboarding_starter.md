# Onboarding replay and starter profile (#7)

- Reference (`addr::profile::`): `register_onboarding_contract` `0x82a0c0`, `apply_onboarding_contract` `0x828750`,
  `onboarding_accessor_contract` `0x5956cc0`, `onboarding_system_offset` `0x72301c0`, `starter_profile_contract` `0x5306b0`,
  `destroy_string_contract` (= `engine::native_text_release`).
- ReSkate: `Extension/Profile/local_profile_runtime.cpp` (`onboarding_manager`, `register_onboarding_hook`,
  `apply_onboarding_event`) and `Extension/Customization/local_customization_runtime.cpp` (`initialize_missing_starter`,
  `initialize_starter_from_expression`).
- What ReSkate does:
  - After the native `register_onboarding(mgr, wrapper, handle)`, it looks up the saved play events `<id>:start` and
    `<id>:complete` and replays them with `apply_onboarding(mgr, success_error, &id, timestamp, count)`.
  - On a new profile, when the `InitRecipeTemplates` expression runs (expression key `0x6ba0e33e`), it calls
    `initialize_starter(false, &definitions, &no_preset)` with the 3 authored starter recipe templates.

## Onboarding system — confidence `sûr`

PC accessor `0x145956cc0`: `mov eax,[0x1472301c0]; add rax,[rcx]; ret` (`onboarding_system_offset`).
PS4 inlines it everywhere: TLS context `fs:[-0x430]` (+ init flag `fs:[-0x428]`), then **`[0x0d1702b0]`** = PS4
`onboarding_system_offset`, presence byte `+0x90`. Same pattern in the PC and PS4 Flow natives below.
ReSkate's `onboarding_manager()` sanity checks: `+0x18 == context`, `+0x90 == 1`, `+0x58` buckets, `+0x60` count.
The `+0x90` check is confirmed on PS4. The other offsets are to verify before use.

## rs_register_onboarding — `0x02f28990` — confidence `sûr`

- Only caller: Flow native `rs_flow_register_onboarding` `0x02f28900`, GUID `66b6d76d 2ed69941 95a0adac cb12a1b2`
  (= PC native `0x14082a730`, only caller of PC `0x82a0c0`).
- PC: `mgr = accessor(ctx); if (mgr[0x90]) register(mgr, wrapper, *handle)`.
  PS4: same test, then `jmp 0x02f28990` with `rdi=mgr, rsi=wrapper, rdx=[r14]` (tail call).
- Bytes `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 81 ec` (generic), unique from 24 B.
- Hook point for ReSkate `register_onboarding_hook`: call the original, then replay the saved events.

## rs_apply_onboarding — `0x02f2c410` — confidence `sûr` (function), `à vérifier` (argument mapping)

- 5 direct callers on both platforms, with the same distribution:

| Caller | PC | PS4 |
|---|---|---|
| `register_onboarding` (×2) | `0x14082a626`, `0x14082a6a6` | `0x02f29850`, `0x02f298dd` |
| play-events load, cached-events loop | `0x1408244a6` (in `0x140824350`) | `0x02f2af81` (in `rs_play_events_apply_cached` `0x02f2ae50`, outlined from `rs_flow_play_events_load`) |
| others | `0x1408193fd`, `0x14081f121` | `0x02f419f0`, `0x02f418c5` |

- **Signature differs:**
  - PC `0x140828750(rcx=mgr, rdx=Error*, r8=&id, r9=timestamp, [rsp+0x20]=count)` starts with
    `call 0x1403b8830; test al,al; je exit` (a merged `return true` predicate, not one of ReSkate's 5 OnlineEnabled sites),
    then `cmp dword [rdx+0x20],0; jne exit`.
  - PS4 `0x02f2c410` starts with `test esi,esi; jne exit`: the **error code is passed by value** in `esi`, and the predicate
    is folded away. In the cached-events loop: `rdi=mgr`, `esi=0`, `rdx=[node]`, `ecx=[node+0x40]`.
  - Likely an LTO argument promotion (compiler), not a version change. Where the timestamp and count go
    (`rcx`/`r8`, possibly dropped) must be decoded before calling it.
- Bytes `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 81 ec` (generic), unique from 32 B.
- Porting: ReSkate builds a success `Error` and passes `&id` (pointer to a C string). On PS4, pass `esi=0` and the decoded
  arguments. The `Error` construction and `destroy_string` release are then unnecessary.

## Starter loadout — `rs_init_starter_loadout` `0x04121630` — confidence `sûr`

- Flow native, GUID `1beb693c b49af441 9cd13a3f 1211ee8d` (= PC `0x1405306b0` = `starter_profile_contract`).
- Same body: `mgr = [loadout_manager]`; if `mgr` and its `[mgr+8]` array is empty, then
  `configure([mgr+8], begin, end)`, `[mgr+0x10] ← *preset`, `byte [mgr+6] ← flag`.
  - PS4 `loadout_manager` global = **`0x0d1afa40`** (= `addr::engine::loadout_manager` PC `0x1471ec8c8`).
  - PS4 `configure` = `0x04133340` (PC `0x140525260`), PS4 assign = `0x07f09c10` (PC `0x143dd1dc0`): matched by call order only, `probable`.
- Signature: PC `(cl=flag, rdx=&definitions, r8=&preset, [rsp+0x58]=byte)`, PS4 `(edi=flag, rsi=&definitions, rdx=&preset)`.
- Bytes `55 48 89 e5 41 57 41 56 53 50 48 8b 1d ff e3 08`, unique at 16.
- Still needed to port `initialize_missing_starter`:
  - the expression-VM hook (`addr::profile::execute_expression_contract` / `execute_profiled_expression_contract`),
    to detect `InitRecipeTemplates` (`0x6ba0e33e`). Not mapped yet. It is a hot path (every expression), see ReSkate's comments;
  - `addr::local_customization::recipe_template_type` and the loadout manager offsets used by ReSkate
    (`[mgr]` state, `+0x198` model, `+0x1b0` binding). Not verified on PS4.
  - Simpler alternative to evaluate: call `rs_init_starter_loadout` from a later, cheaper hook (e.g. after level load),
    instead of hooking every expression.

## Summary

| Item | PS4 | Confidence |
|---|---|---|
| `onboarding_system_offset` | `0x0d1702b0` | `sûr` |
| `register_onboarding` | `0x02f28990` | `sûr` |
| `apply_onboarding` | `0x02f2c410` (signature changed) | `sûr` / args `à vérifier` |
| `starter_profile` | `0x04121630` | `sûr` |
| `engine::loadout_manager` | `0x0d1afa40` | `sûr` |
| expression VM hook | — | not started |
