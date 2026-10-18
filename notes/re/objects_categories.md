# Object Browser categories (1.29) — confidence `probable`, not validated on console

- Reference: `Extension/Objects/local_object_runtime.cpp` (`object_categories_hook`, `update_object_categories`,
  `fill_object_categories`, `local_object_browser_ready`), `Extension/Objects/object_categories.cpp` (`browser_layout`),
  `Extension/Boot/offline_boot.cpp` (Flow `getIsOnlineEnabled` stays native for the Object Browser graph).
- Plugin: `src/features/profile/objects.c` (`local_objects=1`, needs `local_cosmetics=1` and the expression hooks).
- Tool: IDA 9.4, `tools/ida/eboot_129.i64` (offset `addr.h` = IDA ea − `0x400000`).

## Functions and data

| Name (IDA) | IDA ea | `addr.h` | Evidence |
|---|---|---|---|
| `rs_object_subscribe` | `0x244d690` | site `object_subscribe` `0x204d690` | reflected method record `{0x12f4a65f00030008, thunk, 0, fn, …}` at `0xc553a50`; same hash and record as PC `0x14778d918` → `object_subscribe` `0x1407b0860`. Signature `(dest, callback delegate*, group char**)`; without the category service (`sub_244DCE0`) it returns an empty reference |
| response lambda | `0x2499240` | — | builds the result: `ui_alloc(allocator, 32, 8, flags)`, `[0]=qword_BDD7238`, `[1]=qword_CA4AAB8`, `[2]=0x0BBF000000000000` (+1), `[3]=empty array`; parses; invokes the delegate (`desc+0x40` fast path / `desc+0x30` slow path, as the news subscriptions); releases with `sub_77C9950` |
| result vtable / TypeInfo | `0xbdd7238` / `0xca4aab8` | `ADDR_OBJECT_RESULT_VTABLE` / `ADDR_OBJECT_RESULT_TYPE` | above |
| `rs_object_parse` | `0x2499480` | site `object_parse` `0x2099480` | `(begin, end, &result, filter, filter)`: categories every `0xb0` bytes (subcategory vector `+0x88/+0x90`), subcategories every `0x70` (strings at `+0`, `+0x20`, `+0x50`); filters called as `invoker(arg, functor)` (`call [rsi+0x18]`) |
| always-true filter | `0x249a490` (`return 1`), manager `0x249a510`, invoker `0x249a520` (`(*functor)()`) | `ADDR_OBJECT_ACCEPT(_MANAGER/_INVOKER)` | second filter the lambda passes; the first (`0x249a4b0`) compares the category tags (`+0x68` vector of 24-byte strings) to the group |
| `rs_object_release` | `0x77c9950` | site `object_release` `0x73c9950` | releases a reference (`sub_77C9950(&ref)` after the parse and the invoke) |
| Flow `getIsOnlineEnabled` records | A `0xc54e1e0`, B `0xc59e2b0` (DATA) | `ADDR_FLOW_ONLINE_RECORD_A/B` | found by their GUIDs (`global_offline_online_enabled.md`): `+0x50` adapter_args (`0x25b5c10` / `0x2a0bcd0`), `+0x68` adapter (`0x25b5c20` / `0x2a0bce0`), the sites `patch_flow` already patches to 0 |

DTO strings: the PS4 string is 24 bytes, short form with `15 - length` in byte 15, heap form `{data, u32 size, u32
capacity | 1 << 31}` (byte 15 bit 7 set): ReSkate's `ObjectServiceString::set` produces the heap form unchanged. An unset
string is written as an empty short string (byte 15 = 0x0f), not zeros (zeros read as 15 NUL characters).

## Behaviour

- `qdbuildkit` subscriptions are queued (16-byte copy of the delegate object, as news) and answered from the client tick
  once the cosmetics inventory is published, with the owned build-kit objects laid out as `browser_layout` (placement from
  `cosmetics.json`: `group`, `browser_category`, object categories).
- The two Flow records point to plugin adapters returning true only while the running expression is the Object Browser
  graph (key `0x7f3a3f0b`, layout from ReSkate), 0 otherwise (the patched behaviour).
- Not ported: `local_buildkit_limits` (a ReSkate preference, off by default) and `local_buildkit_labels` (missing
  `ID_BK_*` strings of the PC data; whether the PS4 data lacks them is unknown, and the text functions are not mapped).
