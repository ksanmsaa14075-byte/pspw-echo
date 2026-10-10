# progression_service_guard

- Reference: `addr::progression_service_guard::dispatch` (PC RVA `0x329f30`), `progression_call` (`0x85858f`,
  inside `addr::profile::send_contract` `0x858250`), `progression_caller_return` (`0x8585a0`).
- ReSkate: `Extension/Progression/progression_service_guard.cpp`. When the call from `send_contract` passes a
  **null** progression service, skip `dispatch`. Otherwise forward.
- PC binary: `Skate.exe` (reference build), disassembled with objdump. No strings in either function, so the method is call-graph comparison.

## PC call chain

```
post-spawn Flow native 0x14082ab60   (global_offline::post_spawn_progression_return site)
  event = 0x1408251d0(&out, this, arg)
  sys   = ctx + [0x147243658]            (accessor 0x145993fe0), present if byte [sys+0xc0]
  send_contract 0x140858250(sys, &out)   (2 callers: 0x14082abd6, 0x14091744f)
    svc = 0x140690590(backend)           (r15 = backend, r14 = svc)
    dispatch 0x140329f30(svc, &events, &ctx)   at 0x14085859b (single caller), no null test on svc
```

## PS4 chain (CUSA37423 01.25)

```
rs_flow_post_spawn_progression 0x02f2a880 → jmp rs_post_spawn_progression_apply 0x02f2a900
  sys = [rbx+0x18] + [0x0d184828], present if byte [sys+0xc0]        (same +0xc0 flag)
  call rs_play_event_send 0x02f90cb0(rdi=sys, rsi=&event)  at 0x02f2ab60
rs_play_event_send 0x02f90cb0              (2 callers: 0x02f2ab60, 0x030d03f1, like PC)
  r15 = [0x0d1a41e8] (backend_services)
  svc = rs_backend_get_progression_service 0x02c28750(backend)   at 0x02f90e37, lookup in backend+0x490
  rs_progression_dispatch 0x03ca4730(rdi=svc, rsi=&events, rdx=&ctx)  at 0x02f91152, no null test on svc
```

| Item | PS4 | First 16 bytes | Unique from | Confidence |
|---|---|---|---|---|
| `dispatch` | `0x03ca4730` | `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 83 ec` | 24 B | `probable` |
| `progression_call` (call site) | `0x02f91152` (bytes from `0x02f91144`: `4c 89 ff c5 f8 10 00 c4 c1 78 11 44 24 30 e8 d9 35 d1 00`) | — | — | `probable` |
| `progression_caller_return` | `0x02f91157` | — | — | `probable` |
| `send_contract` | `0x02f90cb0` | `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 81 ec` | 32 B | `probable` |
| service lookup (PC `0x140690590`) | `0x02c28750` | `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 83 ec` | 24 B | `probable` |

Evidence for `probable` (not `sûr`: no string, no GUID):
- `dispatch` has exactly one caller, inside `send`, on PC and on PS4. Argument order is (service, events vector, context)
  on both (PC `rcx/rdx/r8`, PS4 `rdi/rsi/rdx`). The PS4 body iterates 0x40-byte event records from `[rsi]..[rsi+8]`.
- `send` has exactly 2 callers on both, one of them in the post-spawn path. That path is identified with certainty
  through its Flow GUID (see `global_offline_online_enabled.md`). The `+0xc0` presence flag of the play-event
  system is identical.
- The service comes from a lookup on the backend object at `+0x490`. That matches the area PC `check_entitlements` uses
  for its `"progression_manager"` lookup (`backend+0x470..+0x490`).
- Earlier candidate `rs_amp_send_immediate_play_event` `0x03ca48d0` is a neighbor in the AMP client layer, not the
  dispatch. It handles a null service by itself.

## Is the guard needed on PS4?

On PC the service is null offline because ReSkate makes `backend_predicate` skip the service registrations.
On PS4 1.25 that registration block runs **unconditionally** (OnlineEnabled folded to true), so the progression
service is probably registered and non-null. **The guard only becomes necessary if the backend_predicate patch
(`global_offline_online_enabled.md`, site 1) is applied**, or if the console shows the service is null anyway.
Planned order: apply both together, or neither. A null `backend_services` would crash earlier, in
`0x02c28750(null)`, on both platforms.

Guard spec (for later): hook `rs_progression_dispatch` `0x03ca4730`. When `rdi == 0` **and** the return address is
`0x02f91157`, return without calling. Otherwise forward.

Version notes: no difference found in this chain. The post-spawn native is split on PS4 (`0x02f2a880` + tail jump to
`0x02f2a900`). That is a compiler difference.

## `rs_play_event_send` hook (`log_event_send=1`, 2026-10-10)

`0x02f90cb0`: `r13 = [rsi]` then `call 0x0ad8e7f0` (strlen) on it and `0x02257e70(&tmp, r13, len)`: the wrapper's first
word is the event id as a C string. Detour displaces `push rbp .. sub rsp,0x118` (20 B, no RIP operand); 32 bytes in
`addr.h` site `play_event_send` (unique at 32, 22 copies of the first 24 B). Read-only logging, the original is called.

## Run 444 (artifact CI 444, commit ac962db, `log_event_send=1`) — console log

Read in the log: `log_event_send installed at …0x2390cb0 … displaced 20 bytes`; BAM state 13 at +48900 ms; no
`play event send` line until the last line (+266471 ms). User report: game still running, panel on "Chargement...".

Deduced: the game sends no play event at all in this phase; the post-spawn progression graph `e7ca650a` evaluates every
frame without reaching its send. Its two other natives are a component lookup (`0x02759c00`) and a `{n}` string formatter
(`0x0655cf60`).
