# global_offline::online_enabled and its 5 callers

- Reference: `addr::global_offline::online_enabled` (PC RVA `0x3b8830`) and return addresses
  `backend_predicate_return` `0x2830c4`, `async_prepare_character_return` `0x7fe2f2`,
  `character_readiness_return` `0x8070d5`, `flow_adapter_return` `0x58e2abe`,
  `post_spawn_progression_return` `0x82ab99`.
- ReSkate: `Extension/Boot/offline_boot.cpp` (`online_enabled_function_hook`).
- PC binary used: `Skate.exe` from the user's Bottles install. SHA-256
  `fbce74d5…88b8f9` equals `supported_build::game_sha256`. Image base `0x140000000`. Read only, never copied into the repo.
- PS4 tools: raw file `input/eboot.bin` (Ghidra address = vaddr + `0x1000000`, text file offset `0x4000`,
  data pointers stored as unrelocated vaddr, so add `0x1000000`), Ghidra MCP.

## 1. What OnlineEnabled reads on PC: nothing

PC disassembly at `0x1403b8830`: `mov al,1; ret; int3`. No global, no config object, no setting.
It is even a COMDAT/ICF-folded `return true`: the same address is referenced **8 537 times** from
`.rodata` (vtables), and receives **1 123 direct `call`s** plus `jmp` thunks (e.g. `0x140797050`).
(Correction: an earlier version of this note said "5 direct calls".) Consequence: a `call 0x1403b8830` on PC
does **not** prove a call to OnlineEnabled. It can be any source-level `return true` predicate merged by the linker.
ReSkate only identifies 5 return addresses as OnlineEnabled (from its own analysis) and leaves all other calls untouched.
Example: `apply_onboarding` (PC `0x140828750`) starts with `call 0x1403b8830; je exit`. ReSkate does not treat it as OnlineEnabled.

**Consequence:** there is no data to patch. On PS4 (Clang + inlining) every caller sees a constant
`true`. Every `!OnlineEnabled()` branch was **constant-folded and removed**. Patching therefore means
restoring the "offline" behavior per site, by hook or code patch. Flipping a value is not possible.

## 2. The PS4 shared leaf still exists, but only for Flow

The Flow callable `getIsOnlineEnabled` is described by a 0x70-byte reflection record:
`[0]0 [8]type* [0x10]flags [0x18]1 [0x20]hash|0x0803 [0x28]GUID(16) [0x38]? [0x40]0 [0x48]08000100 e6ae1191 [0x50]adapter_args [0x58]0 [0x60]native_fn [0x68]adapter`.
These records are data. The hash and GUID are **identical on PC and PS4** (search by `hdr+GUID` on the raw eboot).

| Record | PC | PS4 record | PS4 native fn | PS4 adapter (+0x68) | PS4 adapter_args (+0x50) |
|---|---|---|---|---|---|
| A, hdr `0de4b5f6 0d030800`, GUID `110e49f0 01672341 9cb9b148c27e9d0a` | `0x147eed780` | `0x0cd48b70` | `0x02e34050` | `0x03301bd0` | `0x03301bc0` |
| B, hdr `a877373b 0d030800`, GUID `54326d16 e47fecdf b9c222524430fd81` | `0x147f3db50` | `0x0cd96f10` | `0x02f6a1a0` | `0x037964f0` | `0x037964e0` |

On PC both records share one native fn (`0x140797050` → `jmp` leaf) and one adapter `0x1458e2ab0`
(`call thunk; mov [rbx],al`). The ReSkate return address `flow_adapter_return 0x58e2abe` is in that adapter.

PS4 bytes (functions created in Ghidra 2026-10-06 by `scripts/ghidra/RsCreateFlowFunctions.java`, headless, `-noanalysis`):

| PS4 address | Bytes (first 16) | Unique from | Meaning |
|---|---|---|---|
| `0x02e34050` | `b0 01 c3 90 90 90 90 90 90 90 90 90 90 90 90 90` | 24 B | native `return true` (record A) |
| `0x02f6a1a0` | same | 24 B | native `return true` (record B) |
| `0x03301bd0` | `c6 07 01 c3 90 90 90 90 90 90 90 90 90 90 90 90` | 32 B | adapter A: `mov byte [rdi],1; ret`, OnlineEnabled **inlined** |
| `0x037964f0` | same | 32 B | adapter B |
| `0x03301bc0` | `48 8b 06 c6 00 01 c3 90 90 90 90 90 90 90 90 90` | 48 B | adapter_args A: `mov rax,[rsi]; mov byte [rax],1; ret` |
| `0x037964e0` | same | 48 B | adapter_args B |

Confidence: `sûr` (identical GUID, identical record layout, the bytes match the semantics).
This also explains the earlier session: 3 009 `return true` leaves, none with direct callers.

Note: ReSkate only intercepts the `+0x68` adapter on PC. The `+0x50` form (`0x1458e3040`) still gets `true`.

## 3. The 4 code sites

### Site "backend predicate": `rs_backend_services_ctor` @ `0x03acbfc0`, confidence `probable`

- PC `0x140282fa0` (constructor; allocated with size `0x5d0` by `0x1405aa4ee`). Sequence: `cmp [backend_services],0;
  jne exit; mov [backend_services],this; call OnlineEnabled; test al,al; je 0x1402835ba` then ~40
  service registrations (`0x14027xxxx(this)`). The false target is the common tail:
  `alloc(8)` → `[this+0x5c0]`, `0x140d51170(this)`, context lookup `0xbf0f9789`, register `0xa23a0e7c` with `this+0x550`.
- PS4 `0x03acbfc0`, at `0x03acc0b0`:
  `48 83 3d 30 81 6d 09 00` `cmp qword [0x0d1a41e8],0` / `0f 85 4f f8 00 00` `jnz 0x03adb90d` / … /
  `4c 89 35 15 81 6d 09` `mov [0x0d1a41e8],r14` / `e8 b8 91 2a ff` `call 0x02d75290`, then `call 0x03e2a710(this)`.
  **No test between the publish and the calls.** The OnlineEnabled branch is gone and the online block always runs.
  `0x02d75290` and `0x03e2a710` each have this single caller (PC `0x140747970` / `0x140391bc0`).
  PS4 tail: from ≈ `0x03adb840` (`call [vtbl+0x10](this)`, lookup `0xbf0f9789`, `mov esi,0xa23a0e7c`, `rdx=this+0x528`).
- **PS4 `engine::backend_services` = `0x0d1a41e8`** (`sûr`: same "No Client Prototype" test in
  `rs_check_entitlements`, see `progression_check_entitlements.md`).
- Function: 32 unique bytes `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 81 ec …` (prologue alone = 25 470 hits).
- **Register/stack analysis for a jump `0x03acc0d3` → `0x03adb840`:**
  - Tail entry `0x03adb840` (reached by fall-through after the online block's local cleanups) needs:
    **R13 = this** (`mov rax,[r13]; mov rdi,r13; call [rax+0x10]`, `lea r14,[r13+0x528]`) and
    **RBX = `[0x0ca1b000]`** (stack-guard pointer, read at `0x03adb90d` `mov rax,[rbx]; cmp rax,[rbp-0x30]`).
    RCX/RDX/RSI/RDI/RAX/R14 are rewritten. R12/R15 and `[rbp-0xd8]`, `[rbp-0x108]`, `[rbp-0x110]`, `[rbp-0x120]` are not
    read by the tail. Epilogue `0x03adb916` restores callee-saved registers from the frame built in the prologue.
  - At `0x03acc0d3`: RBX = `[0x0ca1b000]` (loaded at `0x03acbfd4`, untouched until `0x03acc0f9`), R14 = this, R13 =
    caller's value (**not** this). The frame is complete (`sub rsp,0x108` done).
  - So the minimal jump is `mov r13,r14; jmp 0x03adb840` = `4d 89 f5 e9 65 f7 00 00` (8 bytes). It fits exactly over
    `e8 b8 91 2a ff 4c 89 f7` (`call 0x02d75290; mov rdi,r14`) at `0x03acc0d3`.
  - **But this alone is not safe:** the online block also creates a member the rest of the game may use.
    `0x03acde17..0x03acde57`: `alloc(8)` via `0x02241e30([0x0d107790], 8, 8, [0x0d0a90a4])`, vtable `0x0c66dda8`,
    stored in **`this+0x588`** (old value released through vtable `+0x8`). On PC the same 8-byte object
    (ctor `0x140225b20`, vtable `0x14606fa50`) goes to `this+0x5c0` **only on the offline path** (`0x1402835ba`; the
    online path jumps to `0x1402835fd`, after it). PS4 1.25 creates it unconditionally inside the block:
    version or compiler difference. Skipping the block would leave `this+0x588 = 0` (zeroed by `0x03acc0a7`).
  - **Safe patch spec:** a plugin trampoline replacing the call at `0x03acc0d3`. It allocates and constructs the
    8-byte object exactly as above, stores it in `[this+0x588]`, sets R13 = this, then jumps to `0x03adb840`.
    It does not fit in an in-place byte patch. Status `à vérifier`.
  - Open risk: the ~40 services registered by the block may be required even offline on PS4 (e.g. the progression
    service, see `progression_service_guard.md`). Skipping them may move crashes elsewhere. Console test needed before
    deciding whether this site must be patched at all.

### Site "async prepare character": `rs_flow_async_prepare_character` @ `0x02ef0480`, confidence `sûr` (function), `à vérifier` (patch)

- PC `0x1407fdf80` (Flow native, GUID `c3407b98 64d99748 bae518199d527489`, record `0x147f19ab0`).
  On `"Missing DingoAmpCharacterLoadout"`, it builds error `0xc5365a61`, then
  `if (!OnlineEnabled()) → profile::success_contract (0x14084cf30)` instead of the error.
- PS4: same GUID → record `0x0cd75eb8`, native `0x02ef0480`. Adapters `0x035a2b80` / `0x035a2b90` are plain tail `jmp`s to it.
  String `0x0ae5ed34` xref `0x02ef066d` (`48 8d 35 c0 e6 f6 07 48 8d 7d 90 ba 20 00 00 00`): error built, then
  `call 0x02ef0330` directly. **The success branch was removed.**
- Function: 32 unique bytes, prologue `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 81 ec`.
- **PS4 `success_contract`: inlined, no function.** PC `0x14084cf30` builds an error value meaning "success":
  `+0x00` text = `""`, `+0x08` timestamp `0x140745550(0)`, `+0x10` 16 bytes from global `0x1472ff160`, `+0x20` code `0`.
  PS4 builds the same value inline at `0x02ef04d4..0x02ef0525` (normal path of this very function, frame `[rbp-0xa0]`):
  `+0x00` = empty-string sentinel `0x0d0aee48`, `+0x20` = 0, `+0x08` = `FUN_02d743a0(0)` (same timestamp helper as the
  error path), `+0x10` = zeros. It is then completed with `0x08cd7790(&tmp, 0x0d17cc80, &err)`, equivalent of
  PC `0x144669600(&tmp, 0x14723bf60, &err)` on PC's own success path (`0x1407fe241`). Confidence: `probable`.
  A global scan for a standalone builder (`[reg+0x20]=0` + `call 0x02d743a0` in a short function) found nothing.
- **Patch** (reproduces ReSkate "missing loadout → success"): only two jumps reach the error path `0x02ef066d`:
  - `0x02ef04b0` `0f 84 b7 01 00 00` (`je`, backend_services null) → `0f 84 1e 00 00 00` (→ `0x02ef04d4`)
  - `0x02ef04c1` `0f 84 a6 01 00 00` (`je`, loadout null) → `0f 84 0d 00 00 00` (→ `0x02ef04d4`)

  Registers at `0x02ef04d4`: RBX = arg (set `0x02ef049b`), R12 = `&__stack_chk_guard` (`0x02ef0494`), both set before
  the jumps. R14 and RAX are rewritten before use. Same promise object as the error path.
  Semantics: PC's ReSkate path completes with `0x1407e9490(&err, args)` while the redirected PS4 path uses the game's own
  "already ready" success completion. Same result type, different completion helper. Status `à vérifier` (console).

### Site "character readiness": 3 PS4 copies, confidence `sûr`

- PC `0x1408070a0` (Flow native, GUID `79d40bfc f357cc40 8695b8b589b2f501`, record `0x147f1d6e0`):
  `ctx=lookup(0xbf0f9789); p=0x140526a00(ctx); if (p && p[0x99]) return 1; return !OnlineEnabled();`
  With ReSkate forcing false, it **always returns true**.
- PS4 record `0x0cd75f98`:
  - native `0x02ef11d0`: `rdi=[0x0d1a41e8]; if(!rdi) return 0; p=0x02ef0930(rdi); return p && p[0x99]`.
    Bytes `48 8b 3d 11 30 2b 0a 48 85 ff 74 1a 55 48 89 e5` (unique at 16).
  - adapter_args `0x035a2bc0` `rs_flow_character_readiness_adapter_args`: same code inlined. Bytes `55 48 89 e5 53 50 48 8b 3d 1b 16 c0 09 48 89 f3` (unique).
  - adapter `0x035a2c00` `rs_flow_character_readiness_adapter_out`: same code inlined. Bytes `55 48 89 e5 53 50 48 89 fb 48 8b 3d d8 15 c0 09` (unique).
- `return !OnlineEnabled()` was folded to `return 0`. Version difference: PS4 uses `backend_services` directly
  where PC does a context lookup. `0x02ef0930` has 8 callers, so the `+0x99` flag is **not** a safe data patch.
- Proposal: patch the 3 copies to return/store 1 (each body is small and has unique bytes).

### Site "post-spawn progression": `rs_flow_post_spawn_progression` @ `0x02f2a880`, confidence `sûr`

- PC `0x14082ab60` (Flow native, GUID `952711bd d3d7df4d 858274bbbc58b8f1`, record `0x147f29940`):
  `ctx=current_context(); ob=onboarding_accessor(ctx); if (ob[0x90] && (OnlineEnabled() || arg==2)) 0x1408251d0(out,this,arg)`.
  ReSkate returns false until local profile events are active, so the call only happens when `arg==2`.
- PS4 record `0x0cd7fcf8`: native `0x02f2a880`, adapters `0x0367d140` (+0x50) and `0x0367d1d0` (+0x68).
  All three inline: TLS context `fs:[-0x430]`, onboarding system offset `[0x0d1702b0]`, flag `[+0x90]`,
  then **`jmp 0x02f2a900`** (`rs_post_spawn_progression_apply`). The `|| arg==2` test is gone.
- `0x02f2a900` has exactly 3 references: these three `jmp`s (PC `0x1408251d0` has 4 direct callers. The
  3 others are not post-spawn: inlined or different on PS4).
  → **Single hook point**: entry of `0x02f2a900`, skip when `edx != 2` and local profile events are inactive.
- Signature differs: PS4 `rdi`=onboarding system, `rsi`=this, `edx`=arg. PC `rcx`=out buffer, `rdx`=this, `r8d`=arg.
  Only the third argument is used for the decision. Version or compiler difference: check before hooking.
- Bytes: `0x02f2a880` `55 48 89 e5 41 56 53 89 f3 49 89 fe 66 66 66 64` (unique at 48).
  `0x02f2a900` prologue `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 81 ec` (unique at 32).

## 4. Summary and proposal

| ReSkate caller | PS4 | Patch approach | Confidence |
|---|---|---|---|
| flow_adapter | `0x03301bd0`, `0x037964f0` (+ `0x03301bc0`, `0x037964e0` args form) | dynamic in ReSkate (false until local object browser ready): hook the adapters, or static byte `01`→`00` | `sûr` |
| character_readiness | `0x02ef11d0`, `0x035a2bc0`, `0x035a2c00` | return 1 in all 3 | `sûr` |
| post_spawn_progression | `0x02f2a900` entry | single hook, condition on `edx==2` | `sûr` (site), `à vérifier` (signature) |
| async_prepare_character | `0x02ef0480` | retarget 2 `je` to inlined success `0x02ef04d4` | `sûr` (site), `à vérifier` (patch) |
| backend_predicate | `0x03acbfc0` @ `0x03acc0d3` | trampoline: create `this+0x588` object, R13=this, jmp `0x03adb840` | `probable` |

Not found / why: nothing is missing among the 5 sites. Every difference observed is **inlining/constant
folding** (OnlineEnabled always true). Small **version differences** 0.32.2 vs 1.25 exist in the
surrounding code (readiness via `backend_services` instead of a context lookup, post-spawn signature, struct
offsets), but no site has disappeared.

## Port: `patch_readiness=1` (2026-10-10, not tested)

Run 443 (`expr_trace`) shows a graph (`897872d6`, +78941 ms) reading `rs_flow_character_readiness_adapter_out`; run 444
(`log_event_send`) shows no play event sent at all, so the post-spawn path is not the blocker. ReSkate's readiness is always
true offline (`return !OnlineEnabled()` with OnlineEnabled forced false). The plugin overwrites the start of the 3 copies,
after checking their 32 bytes (`addr.h` sites `character_readiness_native/_args/_out`):
- `0x02ef11d0` → `b0 01 c3` (return 1);
- `0x035a2bc0` → `48 8b 06 c6 00 01 c3` (`*[rsi] = 1`, same shape as the patched OnlineEnabled args adapters);
- `0x035a2c00` → `c6 07 01 c3` (`*rdi = 1`).
`0x02ef0930` and its `+0x99` flag stay untouched (8 callers). Async prepare character is not patched: it did not appear in
the run 443 trace.

Run 445 (artifact CI 445, commit 88c6693, `patch_readiness=1`): the 3 sites `bytes OK`, written, `read back matches`.
Same expression graphs as run 443 (487; `897872d6` readiness graph runs once), no play event sent, load screen unchanged.
User report: still "Chargement...", never "Configuration..." again. Deduced: character readiness was not the blocker.

## Port: `async_prepare=1` (2026-10-11, not tested)

Third branch of `rs_flow_async_prepare_character`, not in the section above: `0x02ef04c7 cmp byte [rax+0x98],0` /
`0x02ef04ce 0f 84 79 02 00 00 je 0x02ef074d` (loadout object present but not ready → `0x02d756a0`, asynchronous wait with
callbacks `0x02f10890`/`0x02f108f0`). PC has the same test: `0x1407fdfcd cmp byte [rax+0x98],0; jne 0x1407fe23d` (success).
On PC offline `p` (`0x140526a00`, PS4 `0x02ef0930`) is null because ReSkate's OnlineEnabled=false keeps the AMP services out,
so "Missing DingoAmpCharacterLoadout" → success. On PS4 the services exist, so the object is expected non-null and never ready:
the native waits for AMP forever (deduced, not seen in a log). Port: the three branches go to `0x02ef04d4` (success):
`0x02ef04b0` → `0f 84 1e 00 00 00`, `0x02ef04c1` → `0f 84 0d 00 00 00`, `0x02ef04ce` → `66 0f 1f 44 00 00` (6-byte nop, falls
through to `0x02ef04d4`). Plus a logging hook on the entry (10 first calls, caller), installed before the patches.

Run 451 (artifact CI 451, commit 3d3d1fb, `async_prepare=1`): sites `async_prepare_character`, `_je_backend`, `_je_loadout`,
`_je_pending` all `bytes OK`; the logging hook was installed first (20 bytes displaced), so the patch's own 32-byte check of the
function then failed: `async_prepare: function bytes MISMATCH, nothing patched` (nothing written, by design). Read in the log:
**`+84651 ms rs_flow_async_prepare_character call #1 from Ghidra 0x22b11f3`** (inside `rs_execute_expression`, i.e. an expression
graph native call), 370 ms after the starter loadout (+84281 ms); one call only until +206 s. Failure graph skipped at +43407 ms,
BAM state 13 at +67010 ms. Deduced: the native is called once in the BAM front-end and, unpatched, waits for AMP. Fix: patch
before hooking (the patch does not touch the first 32 bytes).

Run 452 (artifact CI 452, commit 60c90c8, `async_prepare=1`): the 3 patches written and read back, then the hook installed.
Read in the log: **last line +8440 ms (splash, client state 8)**; no `call #1` line, no `watcher started` (+60 s). User report: title
screen, "Démarrer", then a black loading screen that never ends. Deduced: from ≈8.4 s the plugin wrote nothing (client tick and
watcher), while the UI kept running; the patched function was never logged as called. Cause not established.

Run 453 (same build, `async_prepare=0`): normal log (failure graph skipped +37388 ms, BAM state 13 +61527 ms, loadout 3
+81040 ms, watcher +60012 ms, log to +136 s). User report: the world shows, then a front-end "Démarrer" screen comes back
(the client stays on BAM in the log); "Démarrer" again → the purple "Configuration..." screen. Deduced: the run 452 stall
does not occur without `async_prepare`; one run each side, so a coincidence is not excluded. To repeat once with
`async_prepare=1` before analysing the patch further.

## Run 454 (artifact CI 453, commit e382640, `async_prepare=1`, `log_async_prepare=0`) — console log and user report

Read in the log: the 3 async_prepare patches written and read back; failure graph skipped +35827 ms; Root + BAM requested
+36860 ms; state 13 +59246 ms; loadout 3 +76648 ms; **+125557 ms load screen `infos 0`, `reason +0x88 = 0xaa041e8a`
(ExitFromEntity)**: the level entity closed RimeLoadScreen by its own flow (event `0x7c7c4365`, `runtime_load_screen.md`);
log continues to the watcher's 10 min stop. User report: "ça marche".

Deduced: the run 452 stall came from the logging hook on `0x02ef0480` (not installed here), not from the patch. The async
prepare character patch (3 branches → `0x02ef04d4`) is the step the front-end "Configuration..." screen waited for.
Status of the async prepare character sites (`0x02ef04b0`, `0x02ef04c1`, `0x02ef04ce`, target `0x02ef04d4`): **`validé console`**
(run 454, user test). The logging hook `log_async_prepare` must not be enabled (stall, cause not analysed).
