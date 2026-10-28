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

## Expression VM — `rs_execute_expression` `0x022b1970`, `rs_execute_profiled_expression` `0x022b0c60` — confidence `sûr`

Reference: `addr::profile::execute_expression_contract` (PC `0x1416d1190`) and `execute_profiled_expression_contract`
(PC `0x1416d2010`), hooked by ReSkate's `execute_expression_hook` / `execute_profiled_expression_hook`
(`Extension/Progression/local_entitlement_trigger_runtime.cpp`), which call `initialize_starter_from_expression`.

Neither address is a function in the Ghidra project (the region around them was not turned into functions by the
auto-analysis); found with objdump on `input/eboot.bin`. Not created in Ghidra (GhidraMCP 1.4 cannot), disassembly comments only.

- Search: PC computes the bytecode start as `lea ecx,[rcx*4+0x5f]` from `[r8+0x3e/+0x40/+0x42]` of `[vm+0x38]`, then
  dispatches with `cmp ecx,0x3e; ja`. In the PS4 eboot, `[..*4+0x5f]` is followed within 40 lines by `cmp ..,0x3e` only at
  `0x022b19b2` / `0x022b1a3e`, inside `0x022b1970`. The same header code appears at `0x022b0cc8` in `0x022b0c60`.
- Plain `0x022b1970` (PC `0x1416d1190`): `rdi = vm`, `esi = pc` (PC `rcx`, `edx`). Reads `rax = [rdi+0x38]` (current
  resource), `[rax+0x20]`, `[rax+0x24]`, `[rax+0x3e/0x40/0x42]`, `[rdi+0x30]` (instance), as PC. Opcode `cmp al,0x3e`,
  natives called through `call [rcx+0x4]` / `call rax`, as PC.
- Profiled `0x022b0c60` (PC `0x1416d2010`): `rdi = vm`, `esi = pc`, `rdx = profiler`; starts with
  `mov eax,[rdx+0x4400]` (PC `mov eax,[r8+0x4400]`), and its exit path `0x022b1948..0x022b1959` tail-jumps to `0x022b1970`
  (PC `0x1416d2db1: jmp 0x1416d1190`).
- Callers: PC has 3 sites calling profiled then plain (`0x1416d0f27/0f2c`, `0fb3/0fba`, `10dc/10e3`). PS4 has 2:
  `0x022af8d8` (profiled) / `0x022af8e5` (plain) in the function at `0x022af820`, and `0x064e6507` / `0x064e6518` in the
  function at `0x064e6270`. Both read the profiler TLS block (`[0x0d0c2d90]`, size `0x4408`). One PC site less: inlining or
  version, not decided.
- Bytes (unique in the eboot at 24 B, 32 B checked):
  - `0x022b1970`: `55 48 89 e5 41 57 41 56 41 55 41 54 53 50 48 8b 47 38 41 89 f7 48 89 fb 4c 8d 2d ed f1 b7 08 0f`.
    Prologue displaced by a 14-byte detour: `push rbp .. push rax` (14 B, no RIP operand).
  - `0x022b0c60`: `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 83 ec 18 8b 82 00 44 00 00 41 89 f4 83 e8 01 0f 82 c5`.
    Displaced: `push rbp .. sub rsp,0x18` (17 B, no RIP operand).

VM fields read by ReSkate's `initialize_starter_from_expression`, same offsets in the PS4 VM code above:
`[vm+0x38]` current resource, `[resource+0x10]` expression key, `[vm+0x30]` instance, `[instance]` its resource,
`[resource+0x20]` 10-u32 layout, `[instance+48]` constants, `[constants+8+8*i]` asset pointers (`& ~4`).
The `+0x10` key, `+0x20` layout and `+48` constants offsets on PS4 are `à vérifier` (logged by the plugin before use).

## Calling `rs_init_starter_loadout` on PS4

From `rs_init_starter_loadout` and `configure` `0x04133340` (decompiled):
- engine arrays: `p[-8]` = capacity (u32), `p[-4]` = count (u32, `& 0x7fffffff`); the empty array is the sentinel
  `0x0b010ce0` (zeros before it in the eboot). `configure` only reads the source array: count from `p[-4]`, 16-byte
  entries `{resource, presets}`, `resource & ~4` add-ref'd at `+0x10` unless `byte +0x15 & 0x20`; a preset array with
  count 0 is stored as the sentinel.
- `rs_init_starter_loadout(edi = flag, rsi = &entries, rdx = &preset)`: no-op unless `[0x0d1afa40]` is set and its
  `[mgr+8]` count is 0; then `configure(mgr+8, ...)`, `assign(mgr+0x10, *preset)` (`0x07f09c10`, accepts 0), `byte [mgr+6] = flag`.
- Plugin call (as ReSkate `initialize_missing_starter`): flag 0, a static `{cap 3, count 3, 3 × {template, sentinel}}`
  buffer, preset 0. ReSkate's extra checks on the manager (`[mgr]` state 0, `+0x198` model, `+0x1b0` binding non-null) and
  the template type (`recipe_template_type`) are not verified on PS4: logged only, not used as gates. The templates are
  checked by name (`+0x20`, C string), key (`+0x38`) and version (`+0x3c`) against `starter_templates`
  (`CASRecipeTemplate` 2759515148 v2, `SkateboardRecipeTemplate` 1583459055 v1, `MiscUserDataRecipeTemplate` 995494888 v1).
- ReSkate calls it inside the expression hook. The plugin only records the three assets there and calls the function from
  the client tick (CLAUDE.md: game functions from the client tick only), on the next tick.

## Summary

| Item | PS4 | Confidence |
|---|---|---|
| `onboarding_system_offset` | `0x0d1702b0` | `sûr` |
| `register_onboarding` | `0x02f28990` | `sûr` |
| `apply_onboarding` | `0x02f2c410` (signature changed) | `sûr` / args `à vérifier` |
| `starter_profile` | `0x04121630` | `sûr` |
| `engine::loadout_manager` | `0x0d1afa40` | `sûr` |
| `execute_expression` | `0x022b1970` | `sûr` |
| `execute_profiled_expression` | `0x022b0c60` | `sûr` |
| `configure` | `0x04133340` | `probable` |
| empty array sentinel | `0x0b010ce0` | `sûr` |

## Run 442 (artifact CI 442, commit 4ead81b, `starter_loadout=1`) — console log

Read in the log: the three new sites `bytes OK (32)`; both expression hooks installed (14 and 17 bytes displaced). At
+52496 ms (Root + Isle_Of_Grom, client state 12, not on the splash) `InitRecipeTemplates` started once: resource
`0x1243f90220` = instance resource, constants `+0x50`; layout `30 e8 0a 7b 03 00 01 0a 00 00` (u32) = ReSkate's
`{48,232,10,123,3,0,1,10,0,0}`; templates 0..2 OK (name, key, version), all with type Ghidra `0x0d1695f8`. Client tick
+52509 ms: manager `0x104bb3bc60`, `[mgr]` 0, `+0x198` `0x1043d921b0`, `+0x1b0` `0x1000100190002`, count 0; +52510 ms
`rs_init_starter_loadout called, loadout count now 3`. State 13 at +52733 ms. +60044 ms `profile: entitlements ready 1,
play-events ready 1, loadout count 3`; load screen unchanged (`reason 0x888264fd`, spawn phase 6, player present).
No crash. User report (waited 5 min): still "Chargement...", not "Configuration...".

Deduced:
- The PS4 offsets `+0x10` key, `+0x20` layout, `+0x30` constants and the template fields match ReSkate (`validé console`
  for this read path). `0x0d1695f8` is likely the PS4 `recipe_template_type` (PC `0x7229390`): `probable`, not checked in Ghidra.
- `+0x1b0` does not look like a pointer (`0x1000100190002`): ReSkate's binding offset differs on PS4 or the field
  is not a pointer here. Not a gate in the plugin.
- The empty loadout was not what keeps the panel.

## Update 1.29 — `rs_apply_onboarding` arguments — confidence `probable`

IDA `0x2525140` (offset `0x2125140`, site `apply_onboarding`). Prologue: `test esi, esi; jnz <exit>`, then `rdi` kept as
the manager, `strlen(rdx)` on the id, `ecx` stored as the count. All 5 callers load `esi = 0`, `rdx` = id C string,
`ecx = [event+0x40]` (the cached play event count). So `apply(mgr, 0, const char *id, u32 count)`: no Error object,
no timestamp (PC: `mgr, Error*, &id, timestamp, count`).

Plugin (`replay_onboarding=1`, default since 2026-10-17): after the native `register_onboarding`, replays only the saved
play events `<id>:start` / `<id>:complete` with their saved count, as ReSkate. The former "mark every canonical set
complete" replay is removed (user choice: tutorial on a new profile, progress kept afterwards).

## Pause menu opening by itself at spawn (2026-10-28) — `validé console` for the workaround

With every saved onboarding replayed (`:start` and `:complete`, ten sets) the game opened its pause menu (Hub tab) by itself at
the first spawn, after sending `CompleteFTUE:singular` (count grows at every launch). Findings:
- Replay off: the San Vansterdam intro plays and the spawn is Hardcore Plaza; no menu.
- Only `Ent_Intro_Q01_Set` and `Ent_Intro_Q02_Set` replayed: no menu, free roam, but the game then sends
  `QuestSelectionOnboardingSet:start` (Vee line, "Choisis une mission à suivre", step 3/3).
- Intro sets + `QuestSelectionOnboardingSet` replayed as `:complete` only: the intro quest starts ("On se jette sur les jetons",
  Hedgemont Upper Cut).
- Intro, Store, CRAS and QuestSelection replayed (start + complete), the five others out (`skip_onb_5..9`): no menu, works (user).
  So the opener is one of `SecondQuestCompleted`, `RankUp_1`, `RankUp`, `Tattoo`, `Speedline_Modal` (not isolated).
- `DisableFTUE` (ReSkate option, saved true in both services) is never read by the game on this path: `log_user_get` logged only
  7 reads at spawn, none of it. Not sent on `CompleteFTUE:singular` (`skip_ftue_event`, now off): no effect on the menu.
Switches: `skip_onb_0..9` in `RS_CONFIG` (`onboarding.c`).
