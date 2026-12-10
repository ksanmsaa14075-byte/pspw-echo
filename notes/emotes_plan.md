# Emotes: ReSkate pipeline and PS4 plan

Study of 2026-12-10, static only. No game address was needed and none was added. Nothing here is validated on
console. Sources:
- `reference/ReSkate/EmotePacker/`, `Extension/UI/Overlay/chat_emotes.*`;
- `Engine/Vfs/mod_store_copies.*`, `Engine/Vfs/content_catalogs.h`;
- `Extension/Customization/` (item browser, local catalog);
- `Extension/AnimationStudio/game_clips.cpp`.

Evidence on mods comes from Thunderstore samples, mainly `NOBLE1337-Smoke_Session` 2.2.1. The comparison used a host
scan built on `src/modmerge/resource/` and `tools/ooz` (Kraken), against the PS4 1.29 `game/uroot/Data/Gen4b`.

## Two kinds of "emote" in ReSkate

1. **Chat emotes**: `:name:` in the ImGui chat.
   - `EmotePacker` packs `assets/emotes/emotes.json` + `emotes.png` (one atlas, max 256 px per emote, 4096 frames).
   - The pack is baked into `ReSkate.dll` and drawn by `chat_emotes.cpp`. This is not game content.
   - PS4: gap inventory item 34, plugin-side rendering only, out of scope here.
2. **Skater emotes = gesture cosmetics.** The rest of this file covers them.

## ReSkate pipeline for gestures

- A gesture is an ordinary cosmetic item, `items/gestures_all/.../own_*`.
  - Its ItemData `Value` names a value of the gesture enum (`animation/dingo/enum.gesture`), which is the animation
    the game plays.
- Ownership: `local_cosmetic_catalog` owns every installed item that the store catalog does not reserve
  (`content_cache::Catalogs::reserved`). Items unknown to the store catalog (mods) get rarity `collector`.
- Equipping uses the game's 4 native gesture slots of the loadout recipe. The emote wheel is the game's own.
  - ReSkate's item browser lists categories whose name contains `gesture` or `emote`.
- Merge guard: `mod_store_copies` refuses a mod whose items copy a store item's look (error `0x5343`).
  - For gestures, the look key is `gesture <file/class guid> <value>`.
- A mod is a ReSkate Studio native patch: `layout.toc`, `initfs_win32`, `Win32/*.toc`, and `cas_01.cas` in
  `initialinstallpackage` / `defaultinstallpackage`. ReSkate merges it like any other content mod.

## What a gesture mod ships (Smoke Session 2.2.1)

| Superbundle / bundle | Content |
|---|---|
| `items.toc` `win32/characters/customization/configs/cas_main_sharedbundle` | new items `items/gestures_all/noble/own_noble_*` (9 gestures); edited `items/itemmastercollection`; thumbnails `thumbnail/tool/*` (textures) + `thumbnail/cdn/*`; effect blueprints; 18 shader bytecodes `0E2B02F7` |
| `customization.toc` `win32/customization/gesturevfx` | edited `characters/customization/gesturevfxbundle_bundlemanifest` |
| `globals.toc` `win32/configurations/gameconfigurations/delmargameconfiguration` | edited `animation/dingo/enum.gesture` (new enum values) |
| every level root (`bam_levelroot`, `dingolevel_mpr`, `ftue_island`, `isle_of_grom`, `sdm_int_001/002`) | 196 EBX: clips `animation/dingo/c_noble_*`, sequences `seq_noble_*`, edited clip databases `cdb_gesture_{ofb,onb,ofbnb}_{into,loop,exit}_approvedcontent`, edited `fb_enum.gesture`, `audio/music/gestures/dgo_mus_gestureplayer`; 82 resources `4088BF7E` (EClipse clip data, `game_clips.cpp` `eclipse_resource_type`); 1 resource `AA8C66B5` (`audio/music/snapshots/noble_gesturemusic_snapshot`); 8 chunks |
| `emotewheel/emotewheel.ini` | names/icons for a third-party Luau "Emote Wheel" add-on; its README says mod gestures are equipped through the 4 native slots |

## PC vs PS4: what carries over (host comparison, same asset names)

- Gesture item EBX: `items/gestures_all/*` 94/94 identical (sha1); `thumbnail/cdn/*` 184/184 identical.
  `thumbnail/tool/*` (texture EBX) 0/184 identical, as for every texture: the merge converts them already.
- EClipse `4088BF7E` in `bam_levelroot`:
  - 319 vanilla clips are byte-identical PC/PS4; 5083 differ (mostly in size, e.g. facial clips 3356 vs 2908 bytes).
  - Both decoded forms start with the same header (`52 00 00 00 50 00 00 00 00 00 00 00 10 00 00 00`).
  - Example: PS4 `c_proto_ofb_gesture_awardpoints_exit_rfoot_01`, and the mod's `c_noble_ofb_gesture_awardpoints_exit_rfoot_01`.
  - Reading: same format on both platforms. The differences most likely come from the two game versions
    (PC 0.32.2 vs PS4 1.29). Confidence: probable, not proven.
- `AA8C66B5`: the one vanilla resource of `bam_levelroot` is byte-identical PC/PS4.
- `enum.gesture` and `itemmastercollection`: the mod edits them; the EBX merge takes edits.
- Every superbundle the mod touches exists on PS4. The bundles checked by name (`cas_main_sharedbundle`,
  `delmargameconfiguration`, `gesturevfx`, `bam_levelroot`) exist under their `gen4b/` name.

## PS4 status

- **Vanilla gestures owned offline: done.**
  - `src/features/profile/cosmetics.c` (`local_cosmetics=1`) ports `local_cosmetic_catalog`, including `collector` for
    modded items.
  - `customization_offline_plan.md` step 1 ("Gestures" grid owned, 2026-10-31).
  - Equipping uses the native slots and wheel; nothing else to port for them.
- **Gesture mods: blocked in `src/modmerge/vfs/merge.cpp`** (off limits for this study, uncommitted work in MAIN):
  - `make_resource` leaves out every resource type that is neither a texture nor in `taken_as_is()`.
  - `4088BF7E` and `AA8C66B5` are not in that list. So the 82 clips and the music snapshot are dropped ("left out:
    resource ... (type 4088BF7E)" in the merge log).
  - The clip EBX are still added. They keep a raw resource id where the game expects the clip, which is the same fault
    pattern as the map image sets (`mods_custom_map_load.md`, Mirage 2026-11-24). Expected result: crash or hang
    when the level root loads or when the gesture plays.
  - The 18 shader bytecodes (`0E2B02F7`) of the gesture VFX are PC bytecode, and the merge drops them (by design).
    The smoke effects may then lack their emitter shaders. `hang_watchdog.md` already suspects such a dangling
    emitter graph (`eg_gesture_spookydance_smoke_flipbook`).
- No store-copies check (`0x5343`) on PS4. Not needed to make a mod work; port it with the merge if wanted.

## Merge change needed (for the owner of `merge.cpp`)

In `merge.cpp`, next to the other `taken_as_is` constants:

```cpp
// EClipse animation clip (ReSkate game_clips.cpp eclipse_resource_type) and music snapshot: 319 vanilla clips and the
// one vanilla snapshot of bam_levelroot are byte-identical PC/PS4 (notes/emotes_plan.md, confidence: probable).
constexpr std::uint32_t eclipseType = 0x4088BF7E, musicSnapshotType = 0xAA8C66B5;
```

Then add `case eclipseType: case musicSnapshotType:` to `taken_as_is()`. Nothing else: the EBX, chunk, texture and
added-to-existing-bundle paths already cover the rest.

## Next steps

1. Apply the merge change above.
2. Console test, PSN off:
   1. Install `NOBLE1337-Smoke_Session` (or `StrayCats1559-Unity_Dances_And_Emotes`, no VFX, the better first test)
      through the launcher.
   2. Start the game. Merge log: no "left out: resource ... (type 4088BF7E)" line; `bam_levelroot` and the other level
      roots merged, not "left as the game has it".
   3. Customize > Gestures: the mod's gestures (`own_noble_*` / `Own_Unity_*`) are listed, owned, rarity collector.
   4. Equip one in one of the 4 gesture slots, play it from the wheel in free skate. Expected: the animation plays.
      Watch for a hang or crash on level load (dangling clip) and missing smoke (dropped VFX bytecode).
3. If clips play wrong or fault, next RE targets:
   - decode the PC vanilla clip of a differing pair (needs a PC `cas` file, not in this checkout) and diff it against
     the PS4 one, to tell a version change from a platform change;
   - check whether the mod's clip/sequence EBX import `_af/<guid18>/_def` ANT partitions. Their guids differ per
     cook (`mods_custom_map_ant.md`), and the `_def` fix is applied to maps only today;
   - in IDA, the EClipse resource loader (the consumer of type `0x4088BF7E`) to read the header version check.
4. Gesture VFX: compile or map the `0E2B02F7` bytecodes, or accept effects without shaders (same open issue as maps,
   `mods_custom_map_shaders.md`).
