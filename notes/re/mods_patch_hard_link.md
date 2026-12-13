# mods — patch archives that are the mods' own cas files (hard links)

No game address: `link(2)` is FreeBSD syscall 9 (`orbis_syscall(9, from, to)`, GoldHEN SDK `Syscall.c`), and the
sandbox is lifted by the GoldHEN SDK's `sys_sdk_jailbreak` / `sys_sdk_unjailbreak` (`GoldHEN.h`).

Confidence: **probable** for the merge's use (the link itself is console-checked, the game reading through it is not yet).

## Console probe (orbiskate.log 2026-12-13, commit `4020acc`, removed since)

`link probe: link -1 (errno 1); jailbroken: yes, link 0 (errno 0); same file: yes`

- In the game's process, `link` under `/data/OrbiSkate/mods` fails with `EPERM`.
- Between `sys_sdk_jailbreak` and `sys_sdk_unjailbreak` it succeeds, with the same `/data/...` paths, and a byte written
  through one name reads back through the other.

## What the merge does (`src/modmerge/vfs/merge.cpp`, `link_of`)

- A mod file the PS4 game takes unchanged (`Made::as_is`) is not decoded: a bundle chunk or TOC chunk that is not a
  texture's, and a resource of a `taken_as_is` type. Its blocks (Oodle 0x11, 0x15, 0x19, or raw) are ones the eboot
  decodes (`notes/re/mods_cas_codecs.md`).
- Boot merge: the mod's `cas_NN.cas` gets a second name `patch/Gen4b/<package>/cas_MM.cas`, with `MM` the lowest number
  neither Data nor the patch uses (same rule as the patch's own archives, `notes/re/mods_patch_payloads.md`). It is
  declared in the patch `layout.toc`. The entry keeps the mod's offset, size, sha1 and sizes: only the archive changes.
- The jailbreak lasts one `link` call each. The game waits for the boot merge. A live merge (in game) never links:
  it copies the stored bytes, still without decoding them. It does not append to a linked archive either: a mounted patch
  archive with more than one link is a mod's file.
- When a link is refused, the entries of that file are copied as they are stored.
- Linked archives are not padded to 4 KiB pages: the patch's own are, which was never proven needed.

## To check on the console

- The game reads the entries through the linked archives: the mods' meshes, sounds, chunks look and play as before.
- The patch's disk use goes down by the size of the as-is entries (FTP listings show a link at its full size).
