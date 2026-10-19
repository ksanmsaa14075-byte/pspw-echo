# Matchmaker: what the ferry menu calls (1.29) — diagnostic probe

- Context: with `local_travel=1` the ferry menu lists Isle of Grom and SUMR Camp, but both end in
  "Code d'erreur 3011715650 — Le matchmaking a été annulé" and none of the three travel hooks
  (`travel_location_travel.md`) logged a call.
- Tool: IDA 9.4, `tools/ida/eboot_129.i64` (offset `addr.h` = IDA ea − `0x400000`).

## Result — confidence `probable` (addresses), `à vérifier` (role)

| Name | IDA ea | `addr.h` | First bytes |
|---|---|---|---|
| matchmaker singleton | `0xca271a0` | `ADDR_MATCHMAKER 0xc6271a0` | state u32 `+0x1c`, busy byte `+0x1a` |
| `matchmaking_start` (`sub_1FF6D60`) | `0x1ff6d60` | site `0x1bf6d60` | `554889e54157415641554154534881ecb8020000 4c8b2db5ec240a…` |
| `matchmaking_party_start` (`sub_1FF98C0`) | `0x1ff98c0` | site `0x1bf98c0` | `554889e54157415641554154534881ecc8010000 4c8b2555c1240a…` |
| `matchmaking_reset` (`sub_1FF6C10`) | `0x1ff6c10` | site `0x1bf6c10` | `554889e54157415641554154534883ec18 4c8b3d08ee240a` |

## Evidence

1. Error code: `3011715650` = `0xB383B642` = `-1283251646`, the code `sub_256ACB0` gives for matchmaker state 4
   (`*(qword_CA271A0 + 28) == 4`, text ending in `"ancelled"`, `0x64656C6C65636E61`). States 0–2 report no error,
   other states go through `"Matchmaking failed: %s"` (`0xa565827`). The second number in the dialog,
   `-1792426401` (`0x9529BE5F`), was not found.
2. `qword_CA271A0` users (RIP-relative scan of `.text`): the travel natives `0x2402c60` / `0x29b6000` (both jump to
   `rs_travel_matchmaking_request`, hooked), status natives `0x256ac70…0x256b110` / `0x2e0b460…0x2e0b760`, and two more
   natives: `0x256b5b0` / `0x2e0b9f0` → `sub_1FF98C0`, `0x256b5d0` / `0x2e0ba10` → `sub_1FFA300` (which ends in
   `sub_1FF6C10`). Native table entries hold module offsets (e.g. `0xc59e060` = `0x2a0b9f0`, `0xc59e070` = `0x216b5b0`).
3. `sub_1FF6D60` checks `"Platform/Nucleus/Amp/Blaze auth data is missing"` and calls `sub_1FF6C10` (reset) first: the
   real matchmaking start, which fails offline. It is reached only through async callbacks
   (`sub_2014840` ← `sub_1FF6040` ← `sub_20143A0` ← … vtables), so its static callers do not show the menu's path.
4. `sub_1FF98C0(mgr, a2, a3)` looks a party up with `sub_6855C0(qword_CAA09C8, a2, a3)` and returns if none.
5. Prologues: 20 / 20 / 17 bytes before the first RIP-relative load, so the SDK Detour can take them.

## Probe (plugin)

`travel.c` logs each call of the three functions with its arguments, the running expression key and the caller chain
(rbp chain, IDA addresses), and every matchmaker state change from the client tick. Not validated on console.

## Console run (2026-10-19, probe build `96cda75`)

- Lu dans le log: the matchmaker is `state 4 busy 0` from the first client tick (`+4942 ms`) to the end; the ferry test
  logged no `matchmaking_start` / `party_start` / `reset` call and no travel native call.
- Déduit: the menu does not start a matchmaking; it reports the matchmaker's state, left "cancelled" by the failed boot
  login. Fix tried: the client tick sets state 4 (busy 0) back to 0 (`watch_matchmaker`), not validated on console.

## Matchmaker state meaning (IDA) and console run with expr_trace (2026-10-19)

- `sub_1FF8C60` (constructor, sets `qword_CA271A0`) writes `0x400000000` at `+0x18`: **state 4 is the initial idle
  value**, not a failure. The `state 4 → 0` reset of `f803688` was wrong: status natives `0x256ac90` / `0x2e0b4a0` /
  `0x2e0b4d0` return "in progress" for `state < 3`, `0x256ac70` / `0x2e0b460` / `0x2e0b480` read the busy byte `+0x1a`,
  `0x256b0f0` / `0x2e0b6f0` / `0x2e0b710` read `+0x1b`, `0x256b110` reads `+0x20 < 3`. Removed.
- State setter `sub_1FFA480(mm, state, …)`: stores the state only while `+0x1a` is set, then clears it. Error texts of
  `sub_256ACB0`: 3 "Session timed out", 4 "Session was cancelled", 5 "Session terminated due to reconfiguration",
  10 "No Dedicated Game Server found".
- Lu dans le log (census, `5e69793`): picking a ferry destination at `+152573 ms` starts `0x7812457a`
  (NeighborhoodRank/OnEnterLocationSolo, layout `64 912 341 689` = ReSkate's) once, and `0xe819f905`, whose natives
  include `0x2e0b480` (busy) and `0x2e0b4d0` (in progress). Fall-through natives of `0x7812457a` (IDA = Ghidra −
  `0xC00000`): `0x1c2af90 0x1bfac60 0x1bfc080 0x2feba00 0x5d3e320 0x5d4b620`, none of the travel natives.
- Next: the plugin writes the whole resources of `0x7812457a`, `0xbbd6f228`, `0xe819f905` to
  `/data/OrbiSkate/expr_<key>.bin` to read every branch offline.

## Bytecode of OnEnterLocationSolo (console dump, 2026-10-19)

- `expr_7812457a.bin` (resource, 64 KiB; not in git): code at `+0x530` (locals 10/23/49). Every module pointer met in
  the code (any 4-byte offset) includes, at pc 964, `0x29b6030` = the travel_request native variant (busy byte, then
  `rs_travel_matchmaking_request`): the request is in the graph, as on PC, but its branch was not taken offline.
- Natives just before it: pc 644 `0x28c0690` (`qword_CA25FA8`), pc 668 `0x2e0b9b0` (`qword_CA27638`, the Blaze game
  manager, `[+0x98]+0x20 == 1`), pc 808 `0x2f8b6b0` (location owner), pc 920 `0x28f5680`. The VM's branch opcodes were
  not decoded (IDA's analysis of the interpreter at `0x16b1970` is broken), so which test skips the request is open.
- Workaround in the plugin: the expression hooks read the destination from this graph's page (ReSkate's offset `0x68`)
  before and after it runs and queue the local travel, without waiting for travel_request.

## Validé console (2026-10-19, build `9f6285a`): Hedgemont ferry → SUMR Camp

- Lu dans le log: `OnEnterLocationSolo before run -> no local destination`, `after run -> location_mpr` (the page holds
  the destination only once the graph has run), `SUMR Camp … queued (OnEnterLocationSolo)`, lm level
  `Levels/Game/DingoLevel_MPR/DingoLevel_MPR`, `placements: map 'mpr'`, client state 13 on MPR 26 s later, ~5 min of play.
- Seen by the player: matchmaking error dialog ~0.5 s, sky box ~1 s, load screen, then SUMR Camp.
- Not tested yet: Isle of Grom, the way back (`accesspoint_mpr_ferry` / `accesspoint_isleofgrom_ferry`), the stadium door.

## Way back and error flash (2026-10-19)

- Lu dans le log: from the SUMR Camp ferry, "matchmaking cancelled" again and no `travel:` line at all: the way back does
  not run OnEnterLocationSolo. Tried next: the same page read on Matchmaker/OnInitiateLocationTravel (`0xbbd6f228`,
  ReSkate id offset `0x10`), not validated.
- Error flash: the matchmaker reads idle (state 4, busy 0) when the graph ends. When a travel is queued from a graph, the
  plugin now sets the busy byte (`+0x1a`, as the travel natives do) so the poll reads "in progress", and clears it when
  the client is back in state 13 on the new level. Not validated.
- Console run (`ddfd175`): way back from SUMR Camp still fails with no `travel:` line, so neither OnEnterLocationSolo nor
  OnInitiateLocationTravel runs. Busy byte held as planned (`state 4 busy 1` at queue, `busy 0` on MPR). Skater: outfit
  applied 12 s after state 13 in the city (73 s before), 22 s on MPR (82 s before).
- Next probe: once a travel-loaded level is up, every new graph is scanned once for the travel_request natives
  (`0x2402c60`, `0x29b6000`, `0x29b6030`) and the matchmaker status natives; matches are logged (`travel graph`) and
  travel ones dumped to `/data/OrbiSkate/expr_<key>.bin`.
- Console run (`9cb6ac0`): graphs holding travel_request first seen when the SUMR Camp ferry was used (`+391.75 s`):
  `0x4a4701f6`, `0x36ec3cca`, `0x47b964e9`, `0x0677228e` (others at `+322..333 s` came with the level load). The finder's
  6 dumps went to the level-load graphs, but `expr_c7da5306.bin` runs on into the next resource, `0x47b964e9` (header at
  `+0x23f0`), whose constants hold `"location_bam"` (`+0x297` from its header): the ferry back, destination as a
  constant. Plugin: after `0x47b964e9` runs, the destination is looked for in its instance pages (pointer to a
  `location_` id other than the current level), then as a constant in the resource. Not validated.

## Validé console (2026-10-19, build `1cc76a2`): every ferry and the stadium

| Trip | Graph | Lu dans le log |
|---|---|---|
| Hedgemont → SUMR Camp | `0x7812457a` | `-> location_mpr`, state 13 on MPR 29 s later |
| SUMR Camp → San Van | `0x47b964e9` | `-> location_bam`, state 13 on BAM_LevelRoot 18 s later |
| Hedgemont → Isle of Grom | `0x7812457a` | `-> location_isleofgrom`, state 13 on Isle_Of_Grom 24 s later |
| Isle of Grom → San Van | `0x47b964e9` | `-> location_bam`, state 13 20 s later |
| San Van → San Van Open | `0x7812457a` | `-> location_stadium`, state 13 on SDM_INT_001 29 s later |
| San Van Open → San Van | — | reported working by the player; the log copy ends before it |

- The busy byte is held at each queue and released on the new level (`busy 1` / `busy 0`).
- Outfit applied 11 to 42 s after state 13 (`loadouts: load`), not yet explained.

## Probe removed (2026-10-19)

The matchmaker hooks (`matchmaking_start` / `party_start` / `reset`), the state watcher, the graph finder and the bytecode
dump are gone from the plugin; their addresses above stay as evidence. Kept: `ADDR_MATCHMAKER` and its busy byte
(`+0x1a`), held while a graph-queued travel loads.
