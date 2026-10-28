# Event type lookup, construct/destroy, native arrays, game strings (co-op events) - confidence `probable`

IDA `eboot_129.i64`, 2026-10-28. Module offset = IDA - `0x400000`. SysV ABI. PC references: `type_construct` `0x3dd73a0`, `type_destroy` `0x3dd7500`, `event_allocator` `0x72f6e78`, `array_allocate` `0x3dc7540`,
`string_assign` `0x1587620`, `string_destroy` `0x1586050`, and the heap scan `native_type_scan` (not needed on PS4, see 1).

## 1. Finding the type object of a data-defined event by hash: FOUND (better than the PC heap scan)

- `rs_networked_event_deserialize` IDA `0x232f140` (offset `0x1f2f140`, 9179 B, `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 83 ec`) is the NetworkedEvent bit reader (wrapper method): it reads the event hash into `wrapper+0x4c`, then
  `for i in 1..3007: e = qword_CD7EE20[i]; if e && (p = [e+56]) && (sys = [p+32]) { t = rs_type_find_in_system(sys, &hash); if t && (([*t + 4] & 0x3e0) == 0x40) break }`, stores `wrapper+0x50 = t`.
- `rs_type_find_in_system` IDA `0x77cee60` (offset `0x73cee60`, `55 48 89 e5 41 57 41 56 41 55 41 54 53 50 49 89`): `(typeSystem*, const u32* hash) -> typeObject* | 0` (hash-map walk of the system's tables, locked). 
- Registry array `qword_CD7EE20` = offset `0xc97ee20` (slots 1..3007). The type object `T` is a pointer to the type; `*T` = record; record `+0` = hash (u32), `+4` u16 flags (`&0x3e0`: `0x40` struct, `0x80` array), `+6` u16 size, `+0x28` u8 alignment, `+0x2a` u16 field count, `+0x30` construct fn, `+0x40` destroy fn, `+0x48` copy fn, `+0x60` field table (stride `0x18`: `+8` u16 offset, `+0x10` field type object). Verified on the static record `0xc578fa8` (RequestStartSoloChallenge: hash `0x65ab1def`, size 0x20, `+0x30/+0x40/+0x48` are code pointers).
- A type is only valid while its level bundle is loaded (same caveat as ReSkate `type_alive`: re-lookup each time or check `record+0` == hash and `record+0x30` in `.text`).
- Plugin: `lookup(hash)`: the loop above, calling `module+0x73cee60` on the game thread. Alternative: capture `T` in the `rs_send_networked_event` hook the first time the game sends the event.

## 2. type_construct / type_destroy / event_allocator: no function, inline recipe (seen in `rs_networked_event_ctor` and `rs_networked_event_deserialize`)

- Allocator = the **value** of global `qword_C8BBED0` (offset `0xc4bbed0`), flags = `dword_C8B67E4` (offset `0xc4b67e4`).
- `rs_allocate` IDA `0x16d5520` (offset `0x12d5520`, `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 83 ec`): `void* f(allocator, size, align, flags)` (PC `0x14157f040`).
- `rs_free` IDA `0x16d5b60` (offset `0x12d5b60`, `55 48 89 e5 41 57 41 56 41 55 41 54 53 50 8b 47`): `void f(allocator, ptr, 0)`; skip it when `(allocator[12] & 1) != 0`.
- construct: `rec = *T; obj = rs_allocate(A, u16[rec+6], u8[rec+0x28], flags); struct { Address alloc; Address type; } c = {A, T}; (*(void(**)(void*, void*))(rec+0x30))(obj, &c);` returns `obj`.
  Identical to PC `type_construct` (`[rsp+0x20]=allocator, [rsp+0x28]=type; call [record+0x30]`).
- destroy: `(*(void(**)(void*, void*))(rec+0x40))(obj, &T)` then `rs_free(A, obj, 0)` (the failure path of `rs_networked_event_ctor`; the argument is `&T`, a single qword - `à vérifier` against the PC destroy which also passes the allocator).
- The wrapper does not need the plugin to copy: `rs_send_networked_event` copies `value` into a fresh instance (record `+0x48` copy fn), so the plugin may destroy its own `obj` after the call.

## 3. Native arrays inside an event value (CriteriaData[], SentIndexes[], participants u32Array)

- Layout: the field holds `data*`; `data-8` u32 capacity, `data-4` u32 count (bit 31 = flag), elements at `data` (verified on PC `array_append_u32` `0x67c920`: `[rsi-4]` count, `[rsi-8]` capacity, grow = double; and in the PS4 deserializer).
- To size an array field like the game's own reader: `(*(void(**)(fieldType*, void* fieldAddr, u32 n, u32 n, Address alloc))(*fieldType + 0x38))(fieldType, fieldAddr, n, n, A)`, with `fieldType = *(Address*)(fields + i*0x18 + 0x10)` from the record table (`rs_networked_event_deserialize`, `(*(v46+56))(v45, v44, v49, v49, v56)`); then write the elements at `*fieldAddr`; element size = `u16[elemRecord + 6]` (`elemRecord = **(*(*fieldType + 0x30))`; CriteriaData = 0x14 on PC). `à vérifier` at run time (log count/size on the first captured event).
- Fallback, the ReSkate way: `rs_allocate(A, n*elem + 8, 8, flags)`, write `capacity`, `count`, memcpy, `*fieldAddr = block + 8`.

## 4. Game strings (for `challenge_start_request`)

- `rs_string_assign` IDA `0x16eab20` (offset `0x12eab20`, already named): `String* f(String* dst, const char* chars, u32 len)` (`String` = `char*`; empty = `&byte_C8BC348`, offset `0xc4bc348`).
- string destroy is inlined: `if (p != empty && p) { if (rs_allocator_of(p, &alloc, 0) == 0 && !(alloc[12] & 1)) rs_free(alloc, p, 0); }`, `rs_allocator_of` IDA `0x16c9110` (offset `0x12c9110`, `31 c0 80 3d 67 2a 1e 0b 00 41 b9 19 00 00 00 b1`, `(ptr, void** out, int 0)`). Copied verbatim from `rs_challenge_start_request_a` `0x24df510`.
