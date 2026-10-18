# EA name lookups refused (1.29) — confidence `probable`

- Reference: `Extension/Boot/ea_service_block.cpp` (v2.0.2+), hooks the Windows resolvers; see `runtime_ea_service_block.md`.
- Plugin: `src/features/boot/ea_block.c` (`ea_block=1`).
- Tool: IDA 9.4, `tools/ida/eboot_129.i64` (offset `addr.h` = IDA ea − `0x400000`).

## Evidence

- Imports of the eboot matching resolver / addrinfo / hostbyname: only `sceNetResolverCreate/Destroy/Abort/GetError/
  StartNtoa` (plus `sceHttpSetResolveRetry`). No `getaddrinfo`-style import.
- Thunk `0xa43f950` (`addr.h` site `resolver_ntoa_thunk` `0xa03f950`): `ff 25 82 73 e0 01` = `jmp [0xc246cd8]`
  (`__imp_sceNetResolverStartNtoa`, SCE_RELRO). Slot = `ADDR_RESOLVER_NTOA_SLOT` `0xbe46cd8`.
- One code reference to the thunk: `0x44c4bf0` in `sub_44C4850` (DirtySock-style name lookup: copies the host name
  into a 320-byte record, `sceNetResolverCreate`, then `StartNtoa(rid, host, &rec+4, 0, 5, 1)`, `js` on error).

## Behaviour

- The slot value (libSceNet's function, outside the eboot) is kept and called. For `ea.com`, `tnt-ea.com` or a
  sub-domain, the hook calls it with `"invalid."` (reserved TLD, RFC 6761) and returns its result: the game sees the
  resolver's own "no such host" error. No error code is written by the plugin.
- Not covered: lookups done inside `libSceHttp` (the game's `sceHttp*` calls resolve inside the library, not through
  this import). Console tests are done offline anyway.
- Console test 2026-10-18: `collector.errors.ea.com` refused, but the real resolver returned 0 for `"invalid."`
  (offline console): the hook now also writes 0.0.0.0 to the result address.
- Not validated on console.
