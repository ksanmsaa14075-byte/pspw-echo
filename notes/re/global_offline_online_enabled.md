# global_offline::online_enabled

- Reference: `addr::global_offline::online_enabled` (PC RVA `0x3b8830`), callers `backend_predicate_return`
  `0x2830c4`, `async_prepare_character_return` `0x7fe2f2`, `character_readiness_return` `0x8070d5`,
  `flow_adapter_return` `0x58e2abe`, `post_spawn_progression_return` `0x82ab99`.
- ReSkate: `Extension/Boot/offline_boot.cpp`.
- PS4 address: **none**.
- Expected bytes: **none**.
- Confidence: `à vérifier`. Nothing renamed in Ghidra.

## What it is on PC

A shared leaf `mov al,1; ret` (`b0 01 c3` + int3 padding) that answers "is online enabled". ReSkate
detours it and returns false only for 5 exact callers. The Flow callable `getIsOnlineEnabled` reaches it
through a tail-JMP thunk.

## What was searched on PS4 (eboot `input/eboot.bin`, scans done on the raw file, text = file offset `0x4000`, Ghidra = vaddr + `0x1000000`)

1. Strings `OnlineEnabled`, `IsOnline`, `nlineEnable`: no match (the Flow callable is GUID-based).
2. 16-byte-aligned constant-true leaves (`b0 01 c3` and `55 48 89 e5 b0 01 5d c3`): 3 009 found. PS4 form
   is `b0 01 c3` + NOP padding. Only **2** are reached by a direct `call rel32`, each from one site:
   - `0x039952c0` ← `0x03d73173`
   - `0x059cef40` ← `0x04e1ef3c`

   No candidate has the ≥ 4 direct callers + 1 `jmp` thunk seen on PC. All others are vtable slots.
3. Global-flag getters (`movzx eax, byte [rip+x]; ret`, `cmp byte [rip+x],0; setne al; ret`): 9 found,
   none with a `jmp` thunk.
4. PC character-readiness caller uses system hash `0xbf0f9789`. The hash appears very often on PS4,
   with only 10 `mov edi,0xbf0f9789` sites. None is next to a call to a true leaf.
   `FUN_041913d0` ("Failed to start netconn", "No local platform user id…") and `FUN_041609a0` were checked:
   they are not this predicate.

## Conclusion / what is missing

The predicate is most likely inlined and constant-folded by Clang/LTO on PS4. A single hook like PC is
then impossible. Each caller would need its own patch on its branch. Next steps:

- Find the 5 PS4 call sites from their own anchors: backend services creation, async character
  preparation, character readiness / entitlement manager, Flow adapter, post-spawn progression.
  Then locate the inlined test in each.
- Locate the PS4 equivalent of `engine::backend_services` (PC `0x71e17e0`) and its creator.
- Alternative: test on the console whether the game even reaches the menu offline. The PS4 build may
  already fall back differently (DirtySDK "failed to go online" paths exist: `0x0af0cbff`, `0x0af0f193`).
