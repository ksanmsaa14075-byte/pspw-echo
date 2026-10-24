# multiplayer: remote skaters' sounds — 1.29 (started, nothing usable yet)

- Reference: ReSkate `Extension/Multiplayer/Remote/native_audio.cpp`, `native_audio_layout.h`, `native_audio_binding.h`; PC `addr::native_audio`
  (`submit` `0x44a370`, `frame_copy` `0x58d6540`, `frame_reset` `0x58ced60`, `stop_sound` `0x43e540`), `engine::audio_manager` `0x71e3978`,
  `audio_manager_vtable` `0x607b520`, `audio_manager_update` `0x43c2f0` (its slot `+0x20`), `skater_audio_component_vtable` `0x607a500`.
- Tool: IDA 9.4 MCP, `tools/ida/eboot_129.i64`. **Nothing here is validated on console. Nothing is in `addr.h`.**

## Found (candidates)

| Name (IDA) | IDA ea | PC counterpart | Confidence |
|---|---|---|---|
| `rs_sound_manager` (`qword_CE12A28`) | `0xce12a28` | `audio_manager` `0x71e3978` | `à vérifier` |
| `rs_sound_manager_vtable` (`off_C145BA0`) | `0xc145ba0` | `audio_manager_vtable` | `à vérifier` |
| `rs_sound_manager_create` (`sub_88833F0`) | `0x88833f0` | — | `probable` (stores the 1200-byte manager in the global) |
| `rs_sound_manager_update_handle` (`sub_88A1370`, slot `+0x18`) | `0x88a1370` | the target of `submit` (slot `+0x20`) | `à vérifier` |

- Three functions stop a sound the way PC `stop_sound` does (`movzx handle; test; cmp byte [h+2], 0; mgr->vt[+8](mgr, handle); handle = 0`):
  `sub_887D0E0`, `sub_887D130` (destructors of the class `off_C1450E8`) and `sub_888A350` (gets the handle through its own vtable `+0x88`).

## Blocking

- No PS4 function has PC `submit`'s shape (load the manager, `movzx` the handle, jump to slot `+0x20`): it is inlined or goes through
  another manager. Not one of the 103 reads of `qword_CE12A28` calls slot `+0x18` within 10 instructions.
- PC frame masks (`+0x164`, `+0x130`, `+0x124`, `+0xc0` = `0x07ffffff`) have no PS4 match: the 0x220-byte frame layout differs.

## Next

An observe-only probe: hook `rs_sound_manager_update_handle`, log the caller and the first bytes of the frames for the local skater's
handle (found from the skater entity's components), then map the frame layout from the log.
