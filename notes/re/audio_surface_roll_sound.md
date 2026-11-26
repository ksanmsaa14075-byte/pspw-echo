# Skate roll sound: the ground-material audio schematic (custom maps have no roll loop)

Game version 1.29. New area, not reversed before. No ReSkate `addr::` entry (ReSkate does not touch audio).

## Symptom (lu, console, 2026-11-26)

- Stock map San Vansterdam (`BAM_LevelRoot`), same mods: the skate roll sound plays.
- Custom map **bedroom**: the skate roll sound **plays** (lu console, 2026-11-26).
- Custom map Mirage: no roll sound at all.
- Custom map Nuke: a metallic sound on dropping to the ground (impact), but no rolling loop.

So the roll sound is **not** a universal custom-map break: one custom map (bedroom) has it, another (Mirage) does not,
with the **same merge and same mods**. The difference is the **map's own ground data** (what material the map author
assigned to the ground), not a merge bug — the merge faithfully carries what each map holds. bedroom carries a ground
material the PS4 audio schematic recognises; Mirage does not.

## Reading Mirage's ground MaterialId: every path blocked or expensive (2026-11-26)

- klog: silent, no engine complaint (section below). Negative.
- raw map TOC: hashed names + compressed data, only `win32/levels/game/dingolevel_root/...` readable. Negative.
- host EBX decode: the `src/modmerge` decoder is full (`TypeDescriptor.name`, `Object.find`, typed `Value`), but a
  retail map's EBX has `hashedReflectionNames` set, so names come back as djb2 hashes, not `MaterialId`/`GroundMaterial`
  in clear; and the host build needs OpenOrbis + opengnm (not installed) plus the eboot's Oodle for the compressed CAS.
- console: either reverse the game's EAAC / physics-material-per-contact runtime (multi-session, no literal anchor
  found) **or** instrument `src/modmerge` to find and dump each map's ground-material EBX instance by hashing the known
  field names (`MaterialId` etc.) — our code, runs on console with the eboot Oodle, but speculative: unclear the ground
  material lives in an EBX the merge parses rather than inside the opaque physics resource (`physicsType 0x41759364`,
  `taken_as_is`).

**Senior call:** this is a map-authoring limitation of Mirage's port, not a plugin bug. The proportionate fix is on the
map-port side (give Mirage's ground a recognised material, as bedroom has). A plugin-side merge remap is possible but
needs the ground MaterialId from the console first, which is a multi-session reverse for a per-map roll sound.

## IDA (1.29): the audio schematic field names

At `0xa575d77`..`0xa575e9b`, one run of EBX reflection field names of the skate/vehicle audio schematic:

```
Entity ReturnValue MaterialSoundId AudioTags MaterialId WheelMaterial GroundMaterial IsValid Curves
LegacySoundHandle EventName ParameterName Value ... Volume WaveAsset
```

Just above (`0xa575c06`..): `EnableVehicleAudioSchematics`, `EnableMusicManagerSchematics`, `EnableUIAudioSchematics`,
`GroundHeightAudioTags`, … — the audio-system config node.

No code xref to these strings: they are reflection names resolved by hash, so the roll sound is produced by a
**schematic graph** (data), not a single C function. A node reads `GroundMaterial` / `WheelMaterial`, resolves a
`MaterialSoundId` (keyed by `MaterialId`), and plays a `WaveAsset` / `EventName` (or a `LegacySoundHandle`).

## Déduit, à vérifier

- The rolling loop needs the ground under the wheels to carry a `GroundMaterial` / `MaterialId` the schematic maps to
  a sound. A custom map whose ground physics material is absent on PS4 (or a PC-only material id) yields no
  `MaterialSoundId`, so no loop. The impact/drop path resolves through a different (working) branch.
- Same shape as the shader-state loss (`mods_custom_map_render.md`): PC-only data the PS4 game cannot key. If the
  custom maps' ground uses a physics `MaterialId` the PS4 game lacks, the fix is a per-map remap in the merge, the way
  shader states are remapped — only if a PS4 equivalent material exists.

## Audio engine (lu, IDA strings, 2026-11-26): EAAC, hash-resolved, no literal xref

- Engine = EAAC (EA Audio Core): `SamplePlayer`, `SamplePlayerPreMix/PostMix`, `SoundHandle`,
  `LegacySoundHandle`, `EaacPluginGuidEnum_SamplePlayer`. The schematics are `SkaterAudio`, `VehicleAudio`,
  `BoomOperator` (category `Misc`), beside the audio config node (`EnableVehicleAudioSchematics`, …).
- All of these are EBX reflection / schematic names, resolved by hash: **no code xref** to any of them. The skate
  roll sound is produced by a schematic graph and played through EAAC SamplePlayer; neither has a literal anchor to
  hook from directly.
- Physics surface materials are not named by literals either: `Grind`/`Metal`/`Water` in the eboot are a trick-type
  enum, a GPU-backend enum and unrelated — not the surface material table.
- Loggable audio errors with xrefs are generic EAAC bank/slot messages (`audioPatchGroupNull` 2 xrefs,
  `No asset loader was provided…`, `audioNullJob` 8 xrefs); none says "material has no sound".

So a runtime probe needs a dedicated reverse of the EAAC play path **or** the per-contact physics-material lookup.
No shortcut anchor found this session.

## Cheap test to try first (no plugin code)

If the game's own debug output reaches GoldHEN klog, roll on San Vansterdam (sound works) and on Mirage (silent),
and diff the klog: an EAAC bank/patch warning that fires only on Mirage (e.g. `audioPatchGroupNull`) would point at
the failing resource without any reverse.

### Done, result NEGATIVE (lu, console klog, 2026-11-26)

Captured klog across a full session: San Vansterdam (`lm levels/game/BAM_LevelRoot/BAM_LevelRoot`, roll sound OK)
then Mirage (`lm levels/game/dingolevel_reskate_de_mirage/...`, silent). klog carries plenty of game runtime
(EADP, PSM, our plugin), but the audio activity is **identical** in both windows: `music_ui … 'Chillout'`,
`gameplay settings … egf_uisoundselection` / `costumeaudio`, repeated `native settings: write 'newskatersounds' …
changed 0 not saved`, `orbis_audiod.elf`. **No EAAC / schematic / material / bank error in either window.** The
roll-sound failure on Mirage is **silent**: the engine prints nothing. So klog gives no reverse-free lead — it only
confirms the failure is a silent non-resolution (fits "ground MaterialId not in the schematic's table → no
MaterialSoundId → no sound, no error"), not an engine complaint. Next lead is the runtime probe / EAAC reverse.

## Merge-drop diff confirms it is not a dropped resource (lu, forced re-merge, 2026-11-26)

Forced a full re-merge and diffed the `not on PS4` named drops of each map against **bedroom** (roll sound works):

- **Mirage** (no roll sound): drop list **identical** to bedroom — it drops no named EBX or resource bedroom keeps.
- **Nuke** (impact only, no roll): the only extra drop is 3 shader bytecodes (`0E2B02F7`), i.e. render data, no audio.

So the missing roll sound is **not** a resource the merge leaves out: Mirage carries the same named assets as bedroom
yet stays silent. This confirms the senior call above — the difference is the **value** of the ground material in the
map's own data (content), which the merge carries faithfully, not a dropped asset. The merge-drop method (which cracked
Skate3's hang lead) finds nothing here. Reading that material value still needs the hashed EBX decode or a runtime probe
(multi-session). Unchanged verdict: map-authoring limitation.

## Next step (blocked on data)

Host-side comparison, same method that cracked the shader states:
- decode the custom maps' physics / ground-material EBX (their CAS) and read the `GroundMaterial` / `MaterialId` their
  ground uses;
- compare with a stock map (San Vansterdam) that plays the roll sound;
- check whether the custom map's material id exists in the PS4 game's audio-schematic material table.

Needs the custom map mod files (local mod data). Until then this is a mechanism note only, no address in `addr.h`.
