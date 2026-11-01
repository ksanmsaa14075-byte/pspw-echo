# rs_string_get (Update 1.29)

- Reference: `addr::localization` (PC `Engine/Game/Build/20260929/localization.h`): getString `0x3322fd0`, hasString
  `string_exists` `0x3320c70`, id hash `0x3325670`; and `addr::trick_rewrite::resolve_localized_key` `0x2e1ac10`.
- IDA ea `0x68111b0`, offset `0x64111b0`, renamed `rs_string_get`. Confidence: `validé console` (2026-11-01: PROGRESS > CHALLENGES shows the game names).
- Signature: `const char *rs_string_get(uint32_t hash, int32_t *database_out, bool fallback)`. Returns the UTF-8 text,
  or NULL when the id is in no override layer and no loaded database (and, with `fallback`, no fallback string is set).

## Proof

PC (objdump): `resolve_localized_key` `0x142e1ac10` hashes the key (`0x143325670`: `h = 0xffffffff; h = h * 33 + byte`),
asks the object's vtable `+0x188` (has), then calls `0x1433230b0(buffer, capacity, hash, true)`, which calls getString
`0x143322fd0(hash, true)` and copies the returned bytes until NUL: the result is a plain byte string.
getString: override store has → get, else database lookup `0x143324ae0(hash, &out)`, else (fallback) a static string.

PS4 1.29 (Hex-Rays):
- `sub_6810360` allocates `2400` and `1600` bytes into `qword_CC688B0` / `qword_CC688B8`: PC `0x143323100` storing
  `database_loaded` `0x14761b4a0` / `databases` `0x14761b4a8` (same sizes `0x960` / `0x640`).
- `sub_6811350(hash, int *out)` (renamed `rs_string_db_lookup`): walks `qword_CC688B8` rows up to `dword_C6F39E8`,
  binary search of the hash in each table, returns `char *`: PC `0x143324ae0`.
- `sub_68111B0(hash, out, fallback)` (`rs_string_get`): override layers (`qword_CC68E20..28`, `sub_68176C0` has /
  `sub_68175A0` get, mutex held inside), else `rs_string_db_lookup`, else with `fallback` `byte_CC5EE44` or the lookup of
  `dword_CC5EE40`; NULL otherwise.
- `sub_68110C0(hash)` (`rs_string_has`): same layers then `rs_string_db_lookup != 0`.
- `sub_5EEA780(obj, const char *key, char *buf, uint32 cap)` (`rs_resolve_localized_key`): inline hash
  `v8 = -1; v8 = 33 * v8 + byte`, vtable `+392` (`0x188`), then `rs_string_get(v8, &x, 1)` and a byte copy, else
  `strlen` + copy of the key: the PS4 twin of the PC function, which confirms the hash and the return type.
- `sub_5EE9B30`: `sprintf(a1, "%s %s", ..., rs_string_get(0x31269AF5, &v6, 1))`: the result is used as a C string.

Callers: 21 (UI text wrappers `0x5ee7ea0`, `0x5ee7f40`, the format code `0x6812b00`...).

## Bytes

32 expected: `55 48 89 e5 41 57 41 56 41 55 41 54 53 50 89 55 d4 49 89 f7 89 fb 0f b6 05 c3 7c 45 06 84 c0 0f`
(unique in CODE at 32 bytes). Called, not hooked.

## Plugin

`resolve_challenge_texts` (`src/features/progression/challenges.c`), on the game thread (client tick, maintenance):
hashes each catalog `title_key` / `description_key` and copies `rs_string_get(hash, &db, 0)` into a plugin buffer; the
PROGRESS > CHALLENGES card reads the copies. `fallback` is 0 so a missing key gives NULL (the card then shows the id).
Retries each maintenance tick until at least one key resolves (the database may load after the catalog).
