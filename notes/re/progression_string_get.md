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

## Hook of `rs_resolve_localized_key` (2026-11-12, trick ticker names)

- Site `resolve_localized_key`: IDA 0x5eea780, offset `0x5aea780`. 32 bytes (unique in the binary):
  `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 83 ec 18 48 8b 05 98 b2 35 06 41 89 cc 48 89 d3 49 89`.
- Prologue: `push rbp; mov rbp,rsp; push r15..r12; push rbx; sub rsp,18h` (17 bytes, no RIP use). At +0x11 comes
  `mov rax, cs:__stack_chk_guard` (RIP-relative), so the detour displaces only those 17 bytes.
- PC twin: `addr::trick_rewrite::resolve_localized_key` `0x2e1ac10`. ReSkate's `trick_rewrite.cpp` documents that the trick
  ticker's labels come through it.
- On a missing key, the function copies the raw key and returns false. User report 0.1.8: the game's ticker shows
  "BS ID_TRICK_BSBONELESSBACKGRAB" for a BS fastplant.
- Plugin (`src/features/skater/score_hud.c`, cfg `trick_names`): the hook runs on the game's calling thread and calls the original
  first. Only on a miss of an `ID_TRICK_` key, it retries the key without the repeated side (`ID_TRICK_BONELESSBACKGRAB`). If that
  also misses, it writes the key words ("Bonelessbackgrab"). It returns true and logs the first 30 cases.
- Confidence: probable. Waiting for the console test.

### Console test of 2026-11-12 (build 8acd335): no hit, the three sibling resolvers

Lu dans le log: `trick_names installed at 0x5eea780 ... displaced 17 bytes`, but no `trick names:` line. The user still saw
"BS ID TRICK BSBOOST".
Deduced: the ticker resolves through another method of the same vtable. The slot of 0x5eea780 is `SCE_RELRO 0xbfcb398`.
Its neighbours that take a key and copy it raw on a miss (IDA 1.29, decompiled):

| site | IDA | slot | signature | displaced |
|---|---|---|---|---|
| `resolve_key_format` | 0x5eeac60 | +0x38 | `(obj, buf[1024], key, args)`: hash, vtable+0x188, `sub_68122D0` + `sub_6814710` | 20 (`sub rsp,0B8h`) |
| `resolve_key_format_n` | 0x5eeae50 | +0x48 | `(obj, buf, cap, key, args)`: same | 20 |
| `resolve_key_args` | 0x5eeafc0 | +0x58 | `(obj, buf, cap, key, args)`: vtable+0x180 (has by key), `sub_68149D0` | 14 (`push rax`) |

Each has a unique 32-byte pattern in CODE (bytes in `addr.h`). The bytes after the displaced ones are `mov r12, cs:__stack_chk_guard`
(RIP-relative, not moved) or, in `resolve_key_args`, `mov byte [rsi],0`.
All four share `fix_missing_key`. Any other missed key is logged (20 lines at most) to show which resolver the ticker uses.

### Console test of 2026-11-12 (build b9a75a2): no resolver on the ticker's path, hooks removed

Lu dans le log: all four resolvers hooked (bytes OK, displaced 17/20/20/14), and no `trick names:` miss line at all, not even
for keys other than tricks. The user still saw "BS ID TRICK BSBOOST".
Deduced: the UI localises the model's strings by another path. The four resolver hooks and their sites are removed from
`addr.h`; this sheet keeps their addresses.
Fix instead, in `rs_model_write`, which is already hooked (`notes/re/skater_score_hud.md`): a CString value is a pointer to a
`const char *`, as `challenges.c` publishes. When the name member (`0x0002`) carries an `ID_TRICK_` key that misses in
`rs_string_get(hash, &db, 0)`, the value published becomes the key without the repeated side (if the table has it), else its key
words. Each key is worked out once (a table of 64 entries) and keeps its pointer for the whole run.

### Console test of 2026-11-12 (build 7025f41): validé console

Lu dans le log: `trick names: 'ID_TRICK_BSBONELESSBACKGRAB' not in the string table, published as 'ID_TRICK_BONELESSBACKGRAB'`.
The user saw "BS Fastplant" in the game's ticker: the key without the repeated side exists in the table.
