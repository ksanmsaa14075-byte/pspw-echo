# multiplayer: rig bone matrix setter (`pose_output_resolve`) — 1.29

- Reference: `addr::native_skater::pose_output_resolve` PC `0x12e2e50` ("Resolves the current output pose with a signed table index;
  the live 395-bone skater uses -1"). PC prefix `48 83 ec 78 4c 8b 49 20 4c 8b da 49 8b 49 10`; called from the PC animation update
  loop as `(rig, matrix, boneIndex)` (`rcx, rdx, r8d`).
- Tool: IDA 9.4 MCP. Offset `addr.h` = IDA ea - `0x400000`.

## Result — confidence `sûr`, not validated on console

| Name | IDA ea | `addr.h` offset | First 16 bytes |
|---|---|---|---|
| `rs_rig_set_bone_matrix` (`sub_11D6640`) | `0x11d6640` | `0xdd6640` | `48 8b 47 20 48 8b 48 10 48 89 cf 48 c1 ff 3c 83` |

Leaf function, no prologue. SysV: `rdi` = rig, `rsi` = 4x4 float matrix (64 B), `edx` = bone index. Size `0x266`.

## Evidence

- PC: `r9 = [rcx+0x20]` (header), `rcx = [r9+0x10]` (tagged offset), `sar rax,0x3c` (tag), `shl 4; sar 4`, `movsxd rax,[rcx]; shl rax,5; sub rcx,rax`,
  `movzx eax, word [r9+0x1c]`, `edx = [rcx+0x28]`, then matrix -> quaternion (`vsqrtps`, `vdivss`, `vcomiss` on the trace).
- PS4 (decompile): `v8 = [a1+32]`, `v9 = [v8+16]`, `(v9 >> 60) == 1` / `!= 0`, `(16*v9) >> 4`, `v16 = *(u32*)(v10 - 32*(*(int*)v10) + 40)`,
  `v17 = *(u16*)(v8+28)`, same matrix to quaternion sequence (`vsqrtps`, `vdivss`, `vucomiss`).
- Only caller: `sub_B9B6F0` = `rs_skater_anim_update` (bones `first..count`), `a1` = `[[holder+0x78]]`... i.e. `rig`.

Use: not needed to hook. It documents the header/offset-table decode used by `multiplayer_skater_anim_update.md`. Calling it
writes the *render* matrices of the rig from TRS, which ReSkate does not do (it only writes the TRS buffer).
