# User values: typed getters/setters of the save services (Update 1.29)

ReSkate: `Extension/Settings/local_user_settings.cpp` (`user_get_*`, `user_set_*`, `user_value_save`), entries
`addr::profile::user_get_bool/number/integer/string`, `user_set_bool/number/integer/text/string`,
`user_success_callback`, `user_error_callback` (`Engine/Game/Build/20260929/profile.h`). Inventory entry #9.

IDA base: `tools/ida/eboot_129.i64`. Module offset = IDA ea - `0x400000`. All functions renamed `rs_*` in IDA.

## Functions — confidence `probable` (static, never called or hooked on the console)

| Name (IDA) | IDA ea | Offset | PC equivalent | Signature (System V) |
|---|---|---|---|---|
| `rs_user_value_get` | `0x3351e30` | `0x2f51e30` | inlined in `user_get_*` (`0x3f1710..0x3f1e80`) | `(Error *out, service, char **key, shared_ptr<Value> *out, u32 type)` |
| `rs_user_get_string` | `0x3351c40` | `0x2f51c40` | `user_get_string` `0x3f1820` | `(Error *out, service, char **key, CString *out)`, type 1 |
| `rs_user_get_integer` | `0x33520f0` | `0x2f520f0` | `user_get_integer` `0x3f1d70` | `(…, int64 *out)`, type 2 |
| `rs_user_get_number` | `0x3352260` | `0x2f52260` | `user_get_number` `0x3f1710` | `(…, double *out)`, type 3 |
| `rs_user_get_bool` | `0x33523d0` | `0x2f523d0` | `user_get_bool` `0x3f1e80` | `(…, bool *out)`, type 4 |
| `rs_user_get_type5` | `0x3352540` | `0x2f52540` | — | type 5 (array, used by the array setters below) |
| `rs_user_value_save` | `0x1fd36e0` | `0x1bd36e0` | `0x1403ee560` (called by every PC `user_set_*`) | `(service, char **key, shared_ptr<Value> *value, Callback *cb)` |
| `rs_user_set_string` | `0x33504b0` | `0x2f504b0` | `user_set_text` `0x3f4b40` | `(service, char **key, const char *text, Callback *cb)` |
| `rs_user_set_integer` | `0x3350ab0` | `0x2f50ab0` | `user_set_integer` `0x3f4c90` | `(service, char **key, int64, Callback *cb)` |
| `rs_user_set_number` | `0x3350c90` | `0x2f50c90` | `user_set_number` `0x3f49f0` | `(service, char **key, Callback *cb)`, value in `xmm0` |
| `rs_user_set_bool` | `0x3350e90` | `0x2f50e90` | `user_set_bool` `0x3f4de0` | `(service, char **key, bool, Callback *cb)` |
| `rs_backend_profile_settings_save` | `0x1ff58d0` | `0x1bf58d0` | — | `(backend_services) -> save service "profile_settings_save"` |
| `rs_backend_profile_save` | `0x1ff5760` | `0x1bf5760` | — | `(backend_services) -> save service "profile_save"` |
| `rs_backend_audio_save` | `0x1ff55f0` | `0x1bf55f0` | — | `(backend_services) -> save service "audio_save"` |

First 32 bytes of each: `src/build/ps4-1.29/addr.h` (`ADDR_SITES`, names `user_*` and `save_service_*`).
No PC `user_set_string` (CString wrapper) on PS4: inlined or merged with `rs_user_set_string`. `0x3351070` is a second
shared setter taking the value as (pointer, control block), used only by the two array setters `0x33515d0`/`0x3351900`.

## Proof

- Getters: string `"getValue returned OK but valuePtr == nullptr"` (PC `0x146077410`, hash `0xc5365a61` = `3308673633`)
  used by 5 PS4 functions that each call `0x3351e30` with `r8d` = 1..5, then read `value+0x78 == type` and the payload
  at `+0x80` (CString copy for 1, `int64` for 2, `vmovsd` for 3, byte for 4). Same type codes as the PC getters
  (`mov dword [rsp+0x20], 4` in `user_get_bool`, 3 number, 2 integer, 1 string).
- Shared setter: string `"saveValue - key cannot be empty"` (PC `0x146077608`, hash `0xdc41216b`, used by PC
  `0x1403ee560`). Two PS4 users: `0x3351070` (above) and `0x1fd36e0`, whose callers are the 5 typed setters plus 3 inlined
  sites (`0x1fc10c0`, `0x254b3d0`, `0x25c36e0`).
- Typed setters: each allocates a 0xb8-byte block (control block + `dingo.services.save.common.v2.Value` at +0x10), writes
  the type at block `+0x88` (= value `+0x78`) and the payload at block `+0x90` (= value `+0x80`), then calls `0x1fd36e0`.
  Type written: 2 by `0x3350ab0`, 3 by `0x3350c90`, 4 by `0x3350e90`; `0x33504b0` copies `strlen(rdx)` bytes (type 1).
- Service: in `rs_settings_load_user_values` (`0x2054f20`, vtable `0xbd838b8` slot +0x30, no direct caller) the getters
  get `settings+0x58`. The settings object is built in `0x2041070` with `rs_backend_profile_settings_save(x)+0x60`.
  `0x1f728e0` calls `rs_user_get_integer(…, rs_backend_profile_save(backend_services)+0x60, …)` with `rdi` loaded from
  `qword_CAA09C8` = `engine::backend_services` (offset `0xc6a09c8`, `ADDR_ENGINE_BACKEND_SERVICES`) when the platform hash
  is `0xbf0f9789`. The three lookups binary-search the registry at `backend+0x468` for a 128-bit hash of the name
  (`"audio_save"`, `"profile_save"`; `"profile_settings_save"` precomputed); the names are registered by the backend
  constructor `0x3135730` (`backend_ctor`).

## Value and service layout

- `Value`: type `u32` at `+0x78` (1 string, 2 integer, 3 number, 4 bool, 5 array), payload at `+0x80`. String payload:
  16-byte inline buffer, byte `+0x8f` bit 7 set = heap (pointer at `+0x80`); NUL-terminated either way (the getter uses
  `strlen`).
- User value service (`save+0x60`): pending map `+0xa0` (written by the setter, mutex `+0xc0`), confirmed map `+0x90`
  (mutex `+0xe0`), callback queue `+0xb0`, dispatcher `+0x118` (PC `+0x158`). The getter reads pending then confirmed.
  So offline the game already keeps the values it sets for the session; only persistence is missing.
- `Error` (getter return, 0x28 bytes): CString at `+0`, empty = `ADDR_EMPTY_STRING`; code `u32` at `+0x20`, 0 = success.
- `Callback` (64 bytes): vtable `0xbd7b6f0`, std::function manager at `+0x30`. The setter queues it and the dispatch
  (`0x1fd45e0`) runs it only when `+0x30` is non-null: a zeroed callback is never called.
- The insertion (`0x1fd4f60`) copies the key (`memcpy` into a new allocation): the caller's key may live on the stack.

## Plugin use (`local_user_values=1`)

Different from ReSkate on purpose: the typed getters cannot take the SDK detour (13-byte prologue followed by a
RIP-relative `mov`), and the game already serves values from its own maps.

- Hook `rs_user_value_save` (17-byte prologue, no RIP use): records scalar values (types 1–4) of the three known services
  in `player_settings`, then forwards unchanged. `profile_settings_save` uses ReSkate's scopes (bools in `options`, the
  rest in `/settings/gameplay`); `profile_save` and `audio_save` use `/settings/profile_save` and `/settings/audio_save`.
- Client tick: looks up the three services, and once per service pointer calls the typed setters with every saved value
  of that service and a zeroed callback.

Open (needs the console log): whether the game reads its settings before the first client tick hydration; whether the
pending map is ever flushed or its callbacks completed offline (ReSkate answers the callback at once with success).

## Profile options and ReSkate defaults (2026-10-17)

- `0x25c71a0` (1.29) is the PS4 counterpart of PC `get_bool` (`0x86b1c0`: save service lookup `0x140745f40`, then
  `user_get_bool`): `bool (int which, key, bool fallback)`, `which` selects `rs_backend_profile_save` or
  `rs_backend_audio_save`. So the profile options (ReSkate `bool_options`, e.g. `DisableFTUE`) live in `profile_save`.
- Plugin: bools of `profile_settings_save` and `profile_save` share `player_settings('options', key)` (as ReSkate's single
  bool store) and are hydrated into both services; `ReSkate.*` keys are never hydrated.
- `save_db.c` merges ReSkate's `config/defaults` (defaults_version 20: onboarding play events complete, quests
  `Ent_Intro_Q03_A/B` = 5, options incl. `DisableFTUE`, rip score 100000/100000 level 100) once, missing rows only.
  `DisableFTUE` is not an eboot string (data-driven key): whether the game reads it through `profile_save` is `à vérifier`.
  The seeded rip score is stored but not published to the game's model (ReSkate `update_rip_score`, not ported).
