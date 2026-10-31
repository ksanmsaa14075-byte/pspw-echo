# ColorRgb type object — confidence `probable`

ReSkate: `addr::native_cosmetics::color_rgb_type` `0x7780c50`: the initialized ColorRgb type object; ReSkate checks
`[[type]] == 0x885eff59` (type hash), `u16 [[type]+6] == 12` (size) and takes `u16 [type+8]` as the type index of
the `ParamDbKey` it writes.

| | |
|---|---|
| IDA name | `rs_color_rgb_type` (was `qword_CDE1400`), in `.bss`: filled at start-up |
| IDA ea | `0xcde1400` |
| Module offset | `0xc9e1400` |
| TypeInfo data it points to | `qword_C77D2E0` (module `0xc37d2e0`), first 16 bytes `59ff5e88 4580 0c00 a17e1a6824ae33de` |

## Proof

- `0x885eff59` occurs twice in the whole binary: `0xbded550` (a `{hash, …}` table entry in `SCE_RELRO`) and
  `0xc77d2e0`, whose header is `hash 0x885eff59`, flags `0x8045`, size `0x000c` (12 = 3 floats): ColorRgb.
- Its only reference is the static initializer `sub_85B62E0` at `0x85b659a`:
  `lea rax, qword_C77D2E0; mov cs:qword_CDE1400, rax; mov cs:qword_CDE1408, 0xFFFFFFFF0038FFFF` — the type object
  `{info*, u16 index (0xffff until registered), …}`, same shape as the other reflected type objects
  (`rs_float_type` `0xccb6980` etc. are also `.bss`, filled at runtime).
- 10 code references to `0xcde1400` (`0x214c67a`, `0x2166db0`, … `0x68fce76`).

The plugin must read `[0xc9e1400 + base]` at runtime and check hash/size as ReSkate does; the index at `+8` is valid
only once the game registered the type (not `0xffff`).
