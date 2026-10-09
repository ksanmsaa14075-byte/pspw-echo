# Login flow: who creates `rs_dingo_login_manager` and where to say "offline"

Date: 2026-10-09. Static, read-only (Ghidra MCP + objdump on `input/eboot.bin`). Confidence: `sûr` for the facts, `à vérifier` for the proposals.

## 1. Creation chain (PS4 1.25)

- `rs_dingo_login_manager_ctor` `0x041899f0` (renamed from `FUN_041899f0`) has **one caller**: `rs_backend_services_ctor`
  `0x03acbfc0`, call at **`0x03aceb04`** (`e8 e7 ae 6b 00`).
- Context at `0x03aceab0..0x03aceb2b`: the backend constructor allocates `0x1b0` bytes through an allocator vtable `+0x10`
  (`call [rax+0x10]`, result in r15, `je 0x03aceb13` if null), writes its vtable `0x0c624cc0`, calls the login manager ctor on
  `r15+0x10` (`rdi=r14`, `rsi=r13=this`), bumps the refcounts, then registers the object (`call 0x00140fc20`, r13 = backend `this`) like the
  other ~40 services of the "online block".
- This is **inside the online block** of `rs_backend_services_ctor`: the block starts at `0x03acc0d3` (`call 0x02d75290`, the place where
  the `OnlineEnabled` branch was constant-folded away) and ends at the tail `0x03adb840`. `0x03aceb04` lies between them. A jump
  `0x03acc0d3 → 0x03adb840` (the `backend_predicate` trampoline of `global_offline_online_enabled.md`) skips it.
- The login manager vtable `0x0c665ac0` has only the constructor/destructor as code references (`rs_dingo_login_manager_ctor`,
  `FUN_04189f20`). There is **no explicit "start login" decision** in a caller chain: the manager is a component registered in the
  backend service registry and logs in from its own update (the ctor arms a 60 s timer: `now + 60000` in field `+0x148`).
  That update path was not followed.
- Authenticators it creates (ctor): `ID3Authenticator` (field `0x1a`), `Platform` (`0x19`, vtable slot `rs_platform_user_id_check`),
  a third object `0x1b`, `Blaze` (`0x1c`, field `0x10 = param_3`).

## 2. Does the decision pass through `backend_predicate`?

**Yes on PS4.** The login manager is built unconditionally in the online block, which is reached because `OnlineEnabled()` was folded to
`true`. It is the same site as `backend_predicate` (`0x03acbfc0` @ `0x03acc0d3`, status `probable`, needs a trampoline).

PC comparison: **inconclusive.** `Skate.exe` contains the string `dingo_login_manager` (RVA `0x606e718`) but I found no direct
`lea [rip+..]` and no absolute pointer to it, so I could not locate the PC constructor call or check whether it sits in the
online block (PC `0x140282fa0`, offline tail `0x1402835ba`). ReSkate itself does not touch the login manager; on PC it makes
Steam answer "logged on" + a fixed SteamID (`Extension/Boot/offline_steam.cpp`).

## 3. Highest entry points to say "offline, no login"

| Option | Where | Effect | Risk |
|---|---|---|---|
| A (highest) | `backend_predicate` trampoline `0x03acc0d3 → 0x03adb840` | skips the whole online block: no login manager, no ID3, no Blaze, no other online services | The block also creates `this+0x588` (8-byte object) and ~40 services the game may need offline. Needs the trampoline of the fiche. `probable`. |
| B (narrow) | `0x03aceac4`: `74 4d` (`je 0x03aceb13`) → `eb 4d` (`jmp`) | emulates "allocation failed" for the login manager only: ctor and refcounts skipped, r14 = r15 = 0 (`xor` at `0x03aceab5`) registered as a null service | 1 byte. Users of the login manager service may dereference null. `à vérifier`. |
| C (current experiment) | fake `sceNpGetAccountIdA` | passes the `Platform` step only | ID3 and Blaze still need the EA servers. |

Recommendation: try B first (smallest, easy to revert) once C's result is known; fall back to A if other code needs the
registration. Neither is implemented.
