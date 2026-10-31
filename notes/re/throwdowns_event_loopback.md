# Throwdown event loop-back (empty single-recipient EID) on `rs_send_networked_event` - confidence `probable`

IDA `eboot_129.i64`, 2026-10-31 (read-only solo-layer study, IDA 9.4). Module offset (`addr.h`) = IDA - `0x400000`. SysV ABI.
PC reference: `addr::native_throwdowns::send_event` `0x733250`, ReSkate `native_throwdowns.cpp` `send_event_hook` (loop-back part).
Nothing here is in `src/build/`; nothing is validated on console.

- **Site**: `rs_send_networked_event` IDA `0x2339790` (module `0x1f39790`), first 16 bytes `55 48 89 e5 41 57 41 56 41 54 53 48 81 ec 80 00`
  (32: `... 00 00 4c 8b 3d 87 c2 f0 09 49 8b 0f 48 89 4d d8`; bytes 18..24 are RIP-relative). Identification, signature and
  `args[4]` layout: `coop_send_networked_event.md` (`probable`, a log-only hook already exists in `src/features/coop/net_probe.c`).
- **The PC drop exists identically** (decompile): `route = *args[2]; if (route == 1) { eid = *args[3]; if (!eid || !*eid) return; h = djb2(eid) }`
  -> an event addressed to one player whose EID string is empty is **silently dropped before the wrapper is built**. Offline every EID is
  empty, so every host-targeted throwdown event from the local server is lost, as on PC.
- **One function for both realms**: after `rs_networked_event_ctor`, `ctx = [fs:0 - 1168]`; if `ctx` is null or its realm
  (`[ctx + dword_C9FEF48]`) is not the client realm `0xbf0f9789`, the **server path** runs: `net = qword_CA30D48` (module `0xc630d48`),
  `sub_25FF280(net, wrapper, ...)` then `sub_25FF710(net, wrapper)` (server send/queue, not renamed). Client path: realm-map lookup and the
  `vtable+352` dispatcher of `[[[ctx]+dword_CBF6778]+80]+17856`. So the PC hook point (server-realm sends with route 1 and empty EID)
  maps onto this single function: the loop-back is "if realm is server (`0x98bdf455`) and route == 1 and EID empty and the record hash
  (`**args[0]` +0) is one of the throwdown events, call the original with a route variable of 0".
- `à vérifier`:
  1. that route 0 on the server path (`sub_25FF280`: hashes the wrapper's GUID-like key, `[a1+8]` buckets / `[a1+16]` count, allocates a
     40-byte job) reaches the local client (PC comment: "its broadcast route reaches that same local connection");
  2. the throwdown event hashes on 1.29 (`CreateThrowdownQueue 7fac81bb`, ... `Skate_AttemptUpdated b92f774d`): they are EBX data types
     (coop study: such hashes have 0 hits in the eboot), only a runtime log of `net_probe` can confirm them;
  3. that server-realm graphs call this native (and not one of the ~70 typed C++ senders, which take a different path).
- Not needed for the solo loop-back: the class of the `+352` dispatcher, `type_construct`, `participants_changed`.
