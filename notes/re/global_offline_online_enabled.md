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
`.rodata` (vtables), plus 5 direct `call`s and 1 `jmp` thunk (`0x140797050`).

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

PS4 bytes (raw file, the Ghidra listing has **no function** at these addresses: disassembly comments only):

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
- To reproduce ReSkate: jump from `0x03acc0d3` to the tail, skipping the ~60 KB inline block. **Not
  ready**: the register/stack state the tail expects (RBX, R13, R15, `[rbp-0xd8]`) and the PS4 equivalent of
  the `+0x5c0` alloc are not analyzed. Status `à vérifier`. Without a console test it is also unknown whether
  creating these services offline is harmful on PS4.

### Site "async prepare character": `rs_flow_async_prepare_character` @ `0x02ef0480`, confidence `sûr` (function), `à vérifier` (patch)

- PC `0x1407fdf80` (Flow native, GUID `c3407b98 64d99748 bae518199d527489`, record `0x147f19ab0`).
  On `"Missing DingoAmpCharacterLoadout"`, it builds error `0xc5365a61`, then
  `if (!OnlineEnabled()) → profile::success_contract (0x14084cf30)` instead of the error.
- PS4: same GUID → record `0x0cd75eb8`, native `0x02ef0480`. Adapters `0x035a2b80` / `0x035a2b90` are plain tail `jmp`s to it.
  String `0x0ae5ed34` xref `0x02ef066d` (`48 8d 35 c0 e6 f6 07 48 8d 7d 90 ba 20 00 00 00`): error built, then
  `call 0x02ef0330` directly. **The success branch was removed.**
- Function: 32 unique bytes, prologue `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 81 ec`.
- Missing: the PS4 equivalent of `profile::success_contract` (PC `0x84cf30`) to complete with success.
  A single hook point exists (all paths go through `0x02ef0480`).

### Site "character readiness": 3 PS4 copies, confidence `sûr`

- PC `0x1408070a0` (Flow native, GUID `79d40bfc f357cc40 8695b8b589b2f501`, record `0x147f1d6e0`):
  `ctx=lookup(0xbf0f9789); p=0x140526a00(ctx); if (p && p[0x99]) return 1; return !OnlineEnabled();`
  With ReSkate forcing false, it **always returns true**.
- PS4 record `0x0cd75f98`:
  - native `0x02ef11d0` (no Ghidra function): `rdi=[0x0d1a41e8]; if(!rdi) return 0; p=0x02ef0930(rdi); return p && p[0x99]`.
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
| async_prepare_character | `0x02ef0480` | needs PS4 `success_contract` | `sûr` (site), `à vérifier` (patch) |
| backend_predicate | `0x03acbfc0` @ `0x03acc0d3` | jump over the inline block. State not analyzed | `probable` |

Not found / why: nothing is missing among the 5 sites. Every difference observed is **inlining/constant
folding** (OnlineEnabled always true). Small **version differences** 0.32.2 vs 1.25 exist in the
surrounding code (readiness via `backend_services` instead of a context lookup, post-spawn signature, struct
offsets), but no site has disappeared.
