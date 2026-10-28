# SendNetworkedEvent (client -> local server, route 5) - `rs_send_networked_event` - confidence `probable`

IDA `eboot_129.i64`, 2026-10-28 (read-only study + renames, IDA 9.4). Module offset (`addr.h`) = IDA - `0x400000`. SysV ABI.
PC reference: `addr::native_throwdowns::send_event` `0x733250` (thunk, `(signature, output, const Address args[4])`). Corrects `throwdowns_network_event.md`
("not found"): that scan looked for 4-operand natives that inline the dispatch; the real native is the one that calls `rs_networked_event_ctor`
with a type taken from an *operand*.

- **Address**: IDA `0x2339790`, offset `0x1f39790`, size 5576, renamed `rs_send_networked_event`.
- **16 first bytes**: `55 48 89 e5 41 57 41 56 41 54 53 48 81 ec 80 00` (displaced prologue for a detour: 18 bytes = `55 / 48 89 e5 / 41 57 / 41 56 / 41 54 / 53 / 48 81 ec 80 00 00 00`, no RIP-relative operand).
- **Native record**: registered by `sub_2364590` (`lea rdx, sub_2339790` at `0x23648e0`, record `qword_CA2E510`, name hash = `~crc` computed in the init, the name chars end in `...ent`; SendNetworkedEvent is the only candidate). Only one entry (no generic/typed/fast triple).
- **Signature (SysV)**: `__int64 f(<xmm0 ignored>, rdi = unused (PC: output), rsi = unused, rdx = const Address args[4])`, exactly ReSkate's `send_event(0, 0, args)`.
  - `args[0]` = pointer to a variable holding the **type object** `T` (`**args[0]`... decompile `v4 = **(int****)a4`; `*T` = record; the code requires `(record+4 & 0x3e0) == 0x40`, i.e. a struct type; else returns silently).
  - `args[1]` = pointer to the event **value** (instance of the type, copied into the wrapper by `rs_networked_event_ctor`).
  - `args[2]` = pointer to a `u32` route. If `*args[2] == 1` the target EID is `args[3]` -> `String*` hashed djb2 (`5381; h = c ^ (h*33)`), else the target hash is 0. The route is stored in the wrapper (`+0x44`).
  - `args[3]` = `String*` target EID (route 1 only), may be 0 otherwise.
- **Proof**: decompile: `rs_networked_event_ctor(wrapper, T, value)` (the generic `NetworkedEvent` wrapper, vtable `off_BDA0828`, size 104, type id `0x781CD0FA006917D`), then `+0x40 = target hash`, `+0x44 = route`,
  `+0x48 = djb2(client name of the local player)` (the first player of `[ctx+dword_CC11A40]+1224..1232` whose `+64 == 0`), `+0x4c = record hash (**T)`; then client realm (`0xbf0f9789`) lookup in the realm map and
  `net = [[[realm ctx] + dword_CBF6778] + 80] + 17856; (*(*net + 352))(net, wrapper, realmNode)`. The same wrapper/dispatch tail appears in the 70 typed senders (`0x24df710` start request etc.), but only this one takes the type from the operands.
  Same shape as PC: kind check, hash of the EID for route 1, `{type, value, route, eid}`.
- **Wrapper layout** (`rs_networked_event_ctor` `0x232eb60`, clone `0x232f650`, dtor `0x2339290`/`0x23392e0`, factory `0x2339720`): `+0 vtable`, `+8 type id`, `+0x10 = 255 (unset)`, `+0x30 = 2`, `+0x40 target hash`, `+0x44 route`, `+0x48 sender hash`, `+0x4c event (record) hash`, `+0x50 type object`, `+0x58 payload object (shared ptr)`, `+0x60 control block`.
- **Events are raised by graphs through this native**: AttemptFinishedForCriteria `0xb1163054`, SlamObjectHitNetworked `0x453fe31f`, LeaveInProgressRequested `0x2ac7b512`, OnboardingSetRuleComplete `0xc867aece` are not in the eboot at all (searched the 4-byte constants in every segment: 0 hits); they are EBX data types, so the only way a client graph can send them is this native (the 70 other senders are C++ typed events, class ids `...C67D277B`).
- **Plugin hook** `hook(args)`: before the original, `T = *(Address*)args[0]`, `hash = *(u32*)*(Address*)T` (record `+0`), `value = args[1]`, `route = *(u32*)args[2]`. Filter `hash`. For AttemptFinishedForCriteria copy the two array fields (see `coop_event_type_construct.md`, offsets from the record's field table, PC `+8` CriteriaData[] and `+0x10` SentIndexes[], to check). Also **capture `T`** here the first time the game sends each event (alternative to the registry lookup).
- **Plugin call**: `((void(*)(void*,void*,const Address*))module+0x1f39790)(0, 0, args)` from the client tick / a game-called hook on the game thread (CLAUDE.md rule). Client realm only (the function looks up realm `0xbf0f9789` itself, so it does not matter which thread context... it still needs the game thread TLS context to be valid for the player vector read).
- **Not located**: the class of `net` and its vtable `+352` method (read it at run time if ever needed; not needed to send).
- Confidence `probable`: structure and arguments match PC; never called by the plugin. Needs one console log (hook, log hash/route of the first events) to promote it.
- **Hook status (2026-10-28)**: log-only hook installed (`src/features/coop/net_probe.c`, key `coop_probe`, site `send_networked_event`, 18 bytes checked), waiting console confirmation; confidence stays `probable`. Lines: `coop probe: send_networked_event hash 0x... route N value ... type ...`.
