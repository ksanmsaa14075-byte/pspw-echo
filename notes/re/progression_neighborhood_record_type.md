# progression neighborhood record TypeInfo (1.29)

- Reference (`addr::local_neighborhood::`): `neighborhood_type` `0x72517d0` (record model TypeInfo),
  `neighborhood_record_hash` `0x7f675d0` (u32 name hash `0xdcf37866`, u16 size at `+6`).
- Use in OrbiSkate: `models_publish_hook` compares its `type` argument (3rd, `rdx`) with this TypeInfo to spot
  neighborhood records. The `type` argument is `base + TypeInfo global`, as in ReSkate's `publish` calls
  (`base + engine::player_info_type`, `native_party.cpp`).
- Tool: IDA 9.4, `tools/ida/eboot_129.i64` (image base `0x400000`; offsets below are `IDA ea - 0x400000`).

## Result — confidence `probable`

| Name | IDA ea | Offset (`addr.h`) |
|---|---|---|
| `rs_neighborhood_record_type` | `0xca92f48` | `ADDR_NEIGHBORHOOD_RECORD_TYPE 0xc692f48` |
| `rs_neighborhood_record_hash` | `0xc5bf7a8` | `0xc1bf7a8` (not in `addr.h`, evidence only) |

Data, not code: no 16-byte prologue to check. The plugin only compares a pointer with it, it never writes there.

## Evidence

1. The only occurrence of bytes `66 78 f3 dc` (hash `0xdcf37866`) in the whole database is at `0xc5bf7a8` (`DATA`):
   `66 78 f3 dc 45 00 c0 00`. The u16 at `+6` is `0x00c0`, the record size that `unlock_neighborhood_record` already
   relies on (`readable(source, 0xc0)`, flags at `+0xbc`/`+0xbd`).
2. Its only xref is a static initializer, `sub_2F98E60` at `0x2f99fb4`:
   `lea rax, qword_C5BF7A8` / `mov cs:qword_CA92F48, rax`, then the object `0xca92f48` is linked into the type list
   (`qword_CCB6A98`) and registered with `__cxa_atexit`. Same shape as a Frostbite TypeInfo whose `+0` points to its
   TypeInfoData, i.e. the PC pair `neighborhood_type` / `neighborhood_record_hash`.
3. `0xca92f48` is referenced by 10+ code sites (`0x220387a`, `0x2250033`, `0x22512de`, `0x2518980`, `0x25c2d0f`, …).

## The old value `0xbe1f7a8` was wrong on 1.29

The hook used `g_base + 0xbe1f7a8`. On 1.29, `0xc21f7a8` (IDA) sits in the middle of a vtable in `SCE_RELRO`:
the relocations for `0xbe1f780`…`0xbe1f7e0` all point to code (`0x4ccb810`, `0x4ccbc00`, `0x4cdf3e0`, …).
It can never be a `type` argument, so the `+0xbd` write of that branch never ran. It was probably a 1.25 value,
which cannot be checked any more (1.25 files deleted).

Not validated on console.
