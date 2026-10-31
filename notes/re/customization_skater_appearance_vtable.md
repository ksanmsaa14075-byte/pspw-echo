# Skater appearance component vtable — confidence `probable`

ReSkate: `addr::engine::skater_appearance_vtable` `0x61c9ec0` ("Skater appearance entity"). `developer_hoodie_material.h`
and `developer_board_material.h` find the component on the skater / board entity by this vtable
(`read_native_component`), then read its item controllers `+0x90/+0x98/+0xa0` (each item's `+0x48 == component+0x40`,
name `+0x30`, flags `+0xb0`, named material map `+0x1f0`).

| | |
|---|---|
| IDA name | `rs_skater_appearance_vtable` (was `off_BCCC9C8`) |
| IDA ea | `0xbccc9c8` |
| Module offset | `0xb8cc9c8` |
| Constructor | `sub_127D020` (`0x127d020`, 32 bytes `554889e54157415641554154534881ecf8000000488b05f589fc0a4889f3c5fc`) |

## Proof

PC `0x141308xxx` (only code reference to `0x1461c9ec0`, at `0x1413089a5`): `[r14] = 0x1461c9ec0`, secondary vtables
at `+0x38`, `+0x40`, `+0x48`, `+0x240`; `[r14+0x1d8] = float [data+0x90]`, `byte [r14+0x1dc] = 1`, a byte from
`data+0x96`; then a lookup with the hash `0xd6baad2d` stored at `+0x268`.

PS4: `0xd6baad2d` is an immediate in 7 functions; in `sub_127D020` at `0x127d635` it follows
`[r14] = off_BCCC9C8`, `[r14+38h] = off_BCCCC18`, `[r14+40h] = off_BCCCC98`, `[r14+48h] = off_BCCCDC0`,
`[r14+230h] = off_BCCCE10`, `byte [r14+23Ah] = byte [data+96h]`, `[r14+1D8h] = float [data+90h]`,
`byte [r14+1DCh] = 1`, result stored at `+0x258`. Same constructor, fields after `+0x220` moved by `-0x10`
(PC `+0x240/+0x268` -> PS4 `+0x230/+0x258`).

To verify before use: the item controller array `+0x90/+0x98/+0xa0` (below the shift, assumed unchanged), and the
item fields `+0x30` (slot name), `+0x48`, `+0xb0`, `+0x1f0/+0x1f8/+0x1fc` (`rs_publish_materials` confirms `+0x1f0`
and `+0xb0 & 2`). The board uses the same class (ReSkate reads it on the board entity with the same vtable).
