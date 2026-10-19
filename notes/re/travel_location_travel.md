# Location travel: catalogs and travel natives (1.29)

- Reference: `Extension/Travel/local_location_travel.cpp`, `Engine/Game/World/location_travel.h`,
  `addr::local_location_travel::*`, `addr::location_travel::travel_*_contract`.
- Tool: IDA 9.4, `tools/ida/eboot_129.i64` (offset `addr.h` = IDA ea − `0x400000`). Field arrays and type pointers inside
  TypeInfoData hold module offsets.
- Catalog: `pc/catalog/travel.py` on ReSkateCache `25414733` (4 destinations, 5 access points), copied into `travel.c`.

## Result — confidence `probable`

| Name | IDA ea | `addr.h` | Evidence |
|---|---|---|---|
| `rs_travel_location_type` | `0xca92b20` | `ADDR_TRAVEL_LOCATION_TYPE 0xc692b20` | data `0xc5bf648`: `0xf2b75989`, size `0xc0` |
| `rs_travel_access_type` | `0xca928a0` | `ADDR_TRAVEL_ACCESS_TYPE 0xc6928a0` | data `0xc5bf858`: `0x3d9c0623`, size `0x28` |
| `rs_travel_location_event_type` | `0xca929d0` | `ADDR_TRAVEL_LOCATION_EVENT 0xc6929d0` | data `0xc5bfbc8`: `0x4a69d31e`, size 1 |
| `rs_travel_access_event_type` | `0xca92a08` | `ADDR_TRAVEL_ACCESS_EVENT 0xc692a08` | data `0xc5bfc78`: `0x1c5a8a68`, size 1 |
| `rs_travel_prepare` | `0x23f2c00` | site `travel_prepare` `0x1ff2c00`, slot `ADDR_TRAVEL_PREPARE_SLOT 0xc13f198` | `554889e5415741565348 83ec184c8b3d1c2ee509…` |
| `rs_travel_matchmaking_request` | `0x1ff9120` | site `travel_matchmaking_request` `0x1bf9120` | `554889e541574156415541545348 81ecc8000000…` |
| `rs_travel_attribute_request` | `0x2023b60` | site `travel_attribute_request` `0x1c23b60` | `554889e541574156415541545348 81ece8000000…` |
| location owner fields | — | `+0x18` / `+0x38` lists, `+0x178` / `+0x17a` ready | see 3 |

## Evidence

1. Record types: the only `{hash, size}` matches for the four PC records, each stored by the static initializer
   `sub_2F98E60` into the TypeInfo global (`lea rax, data; mov cs:type, rax`), as `progression_neighborhood_record_type.md`.
   Location fields (`+0x60` field array): CString `0x10..0x40`, `0x58`, `0x68..0xa0`; arrays `0x48/0x50/0x60`;
   enum `0xa8`; u32 `0xac/0xb0`; bools `0xb4..0xbb`. Access point: CString `0x0/0x8/0x10/0x20`, u32 array `0x18`.
   The offsets ReSkate writes on PC: same layout.
2. Converters: `rs_travel_locations_response` (`0x2203c30`) publishes the list at `*(owner + 24)` with
   `*(rs_reference_type + 32)`, sends `rs_travel_location_event_type`, then `*(owner + 376) = 1`.
   `rs_travel_access_response` (`0x2205e90`) publishes `*(owner + 56)`, sends `rs_travel_access_event_type`, sets
   `*(owner + 378) = 1`. PC: `+0x20`, `+0x40`, `+0x180`, `+0x182`: −8 everywhere, as the district list (`+0x30` → `+0x28`).
   `rs_location_owner` lookups (`sub_25C3450`) find locations with `rs_model_find(model, &rs_travel_location_type,
   djb2(id), 0, 0)`, as ReSkate.
3. `rs_travel_prepare(out, id)`: lookup `0xbf0f9789`, matchmaker byte `+0x80`, then `sub_23F2CF0(out, mm, id)`, else
   `out[0] = out[1] = &byte_C8BC348` (`ADDR_EMPTY_STRING`): PC `0x786cd0` (`[rax+0x80]`, `0x140791710` or the empty
   construct). No code xref; one pointer in the expression native table at IDA `0xc53f198` (`DATA`). Its prologue is
   13 bytes before a RIP-relative load, so the slot is replaced instead of an inline hook.
4. PC `travel_request` (`0x79c9e0`): `mov rcx,[0x1471ef238]; test; byte [rcx+0x1a]=1; r8=[second]; rdx=[first];
   jmp 0x1405838c0` (`"Matchmaking In Progress..."`). PS4 `0x2402c60` (not a function in IDA, slot `0xc54e400`) is the same
   code with `qword_CA271A0`, tail-jumping to `0x1ff9120`, which references the same string. A second native
   (`0x29b6000`, slot `0xc54e3f0`) packs its arguments and jumps there too: hooking `0x1ff9120(mgr, *first, *second)`
   covers both.
5. PC `travel_attribute_request` (`0x7c5590`): strings `LEVEL`, `LEVELNAME`, `STARTPOINT`, `DSUB`, `;`, `=`. PS4
   `sub_2023B60(attributes, options)`: `LEVELNAME` (`0xa561e5a`) and `DSUB` (`0xa561e64`); no code xref, a pointer in
   `SCE_RELRO` (`0xbd82490`).
6. Expression layouts of the two graphs ReSkate reads (`OnInitiateLocationTravel`, `OnEnterLocationSolo`) are game data:
   the trigger graph layouts measured on the console are byte-identical to ReSkate's, so these are reused as is.

## Artwork (thumbnails) — confidence `à vérifier`

7. Image link schemes: `sub_21E6770` (IDA, xref of `baseitem:` at `0xa55f473`) registers the image loaders for `http:`,
   `https:`, `vfs:`, `fb:`, `baseitem:`, `baseitembg:`. No `cdn:/` handler: the cache's `cdn:/` links cannot be passed as is
   (the same reason `objects.c` leaves category icons empty).
8. ReSkate fields (`local_location_travel.cpp`): `0x40`/`0x88` large image, `0x10`/`0x68` small image (left empty),
   `0x30` black icon, `0x98` white icon; it passes `https://dingo-dev-assets.akamaized.net/cdn/production/<name>-windows-default`.
   Location layout matches the PC one (1. above).
9. Offline the console must not reach EA: the `ps4-default` renditions (BC7 DDS 504x452, stadium 504x260, stored as
   PNG: the raw URLs serve `.dds` as `application/octet-stream` and the game drew nothing, the PNG icons did show) and the four medium
   icons (PNG, hash names, no platform) were downloaded once on PC from that CDN and copied into `orbiskate-assets/travel/`.
   Cache links (ReSkateCache `25414733`): bam `RaBJLO0H…`, grom `2s7lwTBY…`, mpr `hP7runSV…`, stadium `QE-BtJY_…`; water
   icons `c3257fa9…` (white) / `88d760b0…` (black); door icons `1aec0414…` / `912ffb99…`.
10. TLS: `git.lbxmb.fr` serves WE1 → GTS Root R4 → GlobalSign Root CA; ProtoSSL trusts a GlobalSign root (ReSkate
    `live_news.cpp`), not checked which one. Plain `http:` also answers 200 (fallback if `https:` images stay blank).

## Open risk

The travel itself is a `rs_local_level_request` of Root + the destination level (`request_level`). From the splash, that
path stalled at spawn phase 3 (runs 423–426, `runtime_client_tick.md`). Whether it does in the city is untested.

Validated on console for every ferry and the stadium door through the graph hooks (`travel_matchmaker_probe.md`, 2026-10-19); the three native hooks never fire on 1.29.
