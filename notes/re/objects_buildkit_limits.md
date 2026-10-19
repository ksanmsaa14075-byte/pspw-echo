# Build Kit limits: `DingoObjectPersistenceSettings` (1.29) — confidence `probable` (partial, not wired)

Reference: `reference/ReSkate/Extension/Objects/local_buildkit_limits.cpp`, `Engine/Game/Build/20260929/buildkit_limits.h`
(PC type `0x723a510`, vtable `0x61259a0`). Off by default in ReSkate (profile `object_dropper.limits.enabled`).

## Settings class (found with IDA, same scheme as `boot_engine_settings.md`)

- Static initializer `sub_2DE1F50`; class name string `0xa58802d` referenced at IDA `0x2de5864`.
- TypeInfo `qword_CA76F88` (`addr.h` `0xc676f88`), set at `0x2de578b` from TypeInfoData `qword_C596A50` (`addr.h` `0xc196a50`).
- Checked against the PC contract, all equal: size `0xa0`, field count 41, layout `0x7619daa1`, class GUID
  `73 2c 3d 5e b9 c7 42 85 37 6b 90 5a`.
- Field records (array IDA `0xbe130a0`, 24 bytes `{hash, offset, type}`):
  - index 5 at IDA `0xbe13118`: hash `0xd7588b55`, offset `0x84` (max objects), type `0xc8b68d8` (uint32);
  - index 7 at IDA `0xbe13148`: hash `0x045e6e4c`, offset `0x78` (radius), type `0xc8b6980` (float).
  Same hashes and offsets as PC.

## Still missing (nothing is hooked yet)

- Cursor-radius hook: PC `buildkit_grabber_settings_contract` `0x7c3c50` (input of 0x34 bytes, radius at `+0x04`). PS4 function not located.
- Value source: ReSkate reads `max_objects` (1..1024) and `radius_metres` (1..5000) from the profile. No values chosen for the plugin.
- `network_object_extra_budget()` has no PS4 counterpart (phase 2).
