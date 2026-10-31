# progression challenge counts (per-neighborhood ChallengeCounts) (1.29)

- Reference: `addr::profile::challenge_counts_contract` (PC RVA `0x803ec0`, `Engine/Game/Build/20260929/profile.h`),
  ReSkate `Extension/Progression/local_challenge_runtime.cpp` `challenge_counts_hook`: zero the 0x14-byte `ChallengeCounts`
  output, then call the original. The retail function returns **without writing** when the owner is not ready or the
  neighborhood has no index entry, so the VM would read stack garbage.
- Tool: IDA 9.4, `tools/ida/eboot_129.i64` (offset `addr.h` = IDA ea − `0x400000`). Study 2026-10-31, read only.

## Result — confidence `probable`

| Name (renamed in IDA) | IDA ea | Offset | First 32 bytes | Unique from |
|---|---|---|---|---|
| `rs_challenge_counts` (PC `0x803ec0`) | `0x24c0310` | `0x20c0310` | `55 48 89 e5 41 57 41 56 53 50 48 89 d3 41 89 f7 49 89 fe 66 66 66 64 48 8b 04 25 00 00 00 00 80` | 24 B |
| `rs_challenge_counts_worker` (PC `0x1407918c0`) | `0x23e3ef0` | `0x1fe3ef0` | `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 81 ec 88 00 00 00 48 8b 1e 89 55 9c 49 89 cd 48 89 bd` | 24 B |
| `rs_flow_challenge_counts_a` (VM adapter) | `0x2b512d0` | `0x27512d0` | `55 48 89 e5 41 57 41 56 53 50 48 8b 42 08 48 8b` (16) | — |
| `rs_flow_challenge_counts_b` (VM adapter) | `0x2b51370` | `0x2751370` | `55 48 89 e5 41 57 41 56 53 50 48 89 d3 49 89 fe` (16) | — |

## Evidence

1. PC `0x803ec0` (objdump): `(rcx neighborhood, dl visible_only, r8 out)`; gets the challenge owner (`0x1418b6ae0` /
   `0x1458b1a40`), `cmp byte [rax+0x268], 0`, then `call 0x1407918c0(owner, neighborhood, visible_only, out)`.
2. PS4 `rs_challenge_counts` (`rdi neighborhood, esi visible_only, rdx out`): owner = TLS ctx `[fs:0-0x490]` +
   `rs_challenge_owner_offset` (`ADDR_CONTEXT_CHALLENGES_OFFSET`), `cmp byte [owner+0x270], 0` (PS4 ready byte, see
   `progression_challenge_owner.md`), then `jmp rs_challenge_counts_worker(owner, neighborhood, visible_only, out)`.
   Same shape, ready offset `+0x268` → `+0x270` as for every other owner field on 1.29.
3. `rs_challenge_counts_worker(a1 owner, char **neighborhood, char visible, out)`: djb2 (`5381`, `x*33 ^ c`) of the name,
   bucket lookup in `[owner+0x100]` / count `[owner+0x108]` (= `ADDR_CHALLENGE_INDEX`, ReSkate `owner + 0x100`), strcmp on
   the node key, walks the handle vector `node[1]..node[2]`, and at the end writes `out+0` / `+4` / `+8` / `+0xc` (dwords) and
   `+0x10` / `+0x11` (bytes): 0x12 bytes of the 0x14-byte `ChallengeCounts` (`rs_challenge_counts_type`, size `0x14`,
   `progression_challenge_catalog_natives.md`). When the name is **not** in the index it returns before any write: the exact
   case ReSkate guards.
4. Callers of the worker: `rs_challenge_counts` and the two VM adapters only. The adapters **inline** the wrapper (they read
   the args from the VM frame and `jmp` straight to the worker), and nothing references `rs_challenge_counts` itself
   (no code xref, no relocation addend found). So on PS4 the hook must go on the **worker**, not on the PC-equivalent wrapper.

## Port notes (not done here)

- Detour site: `rs_challenge_counts_worker`, 20 bytes displaced (`push rbp; mov rbp,rsp; push r15; push r14; push r13;
  push r12; push rbx; sub rsp,0x88`), no RIP-relative operand. Hook: `memset(out, 0, 0x14)` then original (only when
  `local_challenges` is on), as ReSkate.
- Symptom it fixes (deduced, not seen in a log): garbage challenge counts per neighborhood (map/progress UI) for a
  neighborhood without local entries. Not linked to the solo start block.
