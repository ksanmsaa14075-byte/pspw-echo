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

## 4. Console results (2026-10-09, user reports + logs)

| Test | Dialog | Codes |
|---|---|---|
| no patch | "Impossible de se connecter. Connecte-toi à ton compte PSN..." | `3471181034` (`0xcee604ea`), `[-1791576866]` (`0x9536b4de`) |
| `patch_np` (fake NP account id) | same | same code. Log: patch written and read back, `platform id cache = 0x52534b41` (read at +60 s) |
| `patch_login` (option B, `je`→`jmp` at `0x03aceac4`) | "Toutes nos excuses, une défaillance interne s'est produite..." | **`3308673633` (`0xc5365a61`)**, `[-1791578899]` (`0x9536aced`). Log: `patch_login: written ... read back matches`, no crash |

`0xc5365a61` is the generic internal-error code used at 215 places in the eboot (also "Failed to start netconn", "No Client Game Manager"...).

### Why option B changes the error to `0xc5365a61` (`probable`: the dialog does not show the message text, only the generic code used at 215 sites)

`FUN_02d35af0` (called only by `FUN_04187eb0`) is a login entry: it looks up the service named `"login_manager"` in the
backend registry (map at backend `+0x468`); if it is null it raises **"missing login manager"** (string `0x0ae5c0d6`) with code
`0xc5365a61`. Same family: `"missing auth provider"`, `"Failed to update the Default CERT/INT Amp hostname"`, and a Flow
native `FUN_02f69090` ("No Login Manager", string `0x0ae5fc15`, Flow record `0x0cd96720`, adapters `0x03795a10`/`0x03795a80`).
So **something asks for the login on its own**: skipping the login manager does not stop the request, it only changes the failure.
Option B is therefore not enough, and reverts to a different error (the second number differs by 2033).

Login stages named in the eboot: `DingoLoginStage_Platform / Nucleus / Amp / RemoteSettings / AmpData / Blaze`, actions
`WaitForPlatformLogin / WaitForNucleusLogin / WaitForAmpLogin / WaitForBlazeLogin` (string `0x0ae5c239..`, referenced from a
vtable-like data block at `0x0c584380`).

### Revised direction

- Faking the NP state and the login stages one by one is a large job (see `runtime_np_state.md`).
- ReSkate on PC does not fake the login either: item #6 of `00_offline_inventory.md` (`menu_entry_hook`) replaces the splash screen's
  failure ("session join fail") by loading the local menu level. The PS4 equivalent (`runtime::menu_expression` and the level request
  queue) is **not found yet** (`runtime_menu_session_failure.md`). That is probably the real "highest entry point": react to the failure
  screen, not to the login.
- Open: who calls `FUN_04187eb0` (the trigger of the login), and where the splash flow decides to show the error.

### 5. Chain found afterwards (read-only, 2026-10-09)

- `FUN_04187eb0` (`0x04187eb0`..`0x041880af`), the only caller of `FUN_02d35af0`, has **no direct caller**: it is slot of the vtable
  `0x0c665a00`, which the login manager constructor stores in its third authenticator object, the one named **`"Amp"`**
  (`0x0ae5c061`). So it is the Amp authenticator's login step, driven by the login manager's own state machine
  (strings: `Idle`, `WaitForPlatformLogin`, `WaitForNucleusLogin`, `WaitForAmpLogin`, `WaitForRemoteSettings`, `WaitForAmpData`,
  `WaitForBlazeLogin`, at `0x0ae5c239..`).
- Consequence for the previous section: with `patch_login` the constructor (and therefore the `Amp` object) is skipped, so the exact origin
  of the new `0xc5365a61` is **not proven** (another consumer of `login_manager`, e.g. the Flow native `FUN_02f69090`, may raise it).
- Settings with the login behaviour exist by name: `ClientAutoLoginEnabled`, `IsAnonymousLoginAllowed`, `LoginMaxRetryCount`,
  `ClientLoginTimeoutSeconds`, `BypassLoginQueue`, `EnableAmpLoginQueue`, `RetryLoginIntervalMs`. Their only code reference found is the reflection
  initializer `FUN_037a2dd0` (declares fields), so who reads them is open. If one of them can be set from game data/config, it would be a
  much higher entry point than any patch (not checked).
- Where the splash shows the failure: not found (see `runtime_menu_session_failure.md`).

### 6. New experiments (opt-in files in `/data/ReSkate/`)

- `patch_flow`: the 4 `getIsOnlineEnabled` Flow adapters return false (imm8 `01`→`00`). Bytes verified first.
- `scan_menu` (needs `watch`): read-only scan, from +60 s every 30 s, for the 40-byte splash failure header of `menu_entry.h` in CPU RW regions
  outside the main module; logs the address of the first hit.

## 7. Login state field (2026-10-11, static, read only) — confidence `sûr`

- State names: strings `0x0ae5c234` `"Idle"`, `0x0ae5c239` `"WaitForPlatformLogin"`, … `0x0ae5c297` `"WaitForBlazeLogin"`, held in a
  table of 10 pointers at **`0x0c584378`** (`get_xrefs_from 0x0c584378` → `0x0ae5c234`; `0x0c584380` → `WaitForPlatformLogin`,
  `0x0c584390` → `WaitForAmpLogin`). Its only users are in `FUN_0418aff0` (`0x0418b103..0x0418b280`).
- `FUN_0418aff0(this, target, ...)`: `if ([this+0x68] != target)` builds `"Current state " + name[[this+0x68]] + " does not match
  target: " + name[target]` (index `< 10`, else `"Unknown"`), raises error `0xc5365a61` through `FUN_0418b5e0`, returns
  `[this+0x68] == target`. So **`u32 [this+0x68]` is the login state** (index into the table).
- `rs_dingo_login_manager_ctor` `0x041899f0`: `rbx = rdi` (`0x04189a15`), `dword [rbx+0x68] = 0` (`0x04189a3d`, Idle),
  `[rbx] = 0x0c665ac0` (`lea rsi` `0x04189a68`, store `0x04189aab`): the object starts with vtable `0x0c665ac0`
  (2 code references, ctor and dtor, as noted in §1).
- Note: `0xc5365a61` is the code shown with `patch_login` (§4); this check is one of its sources.

Plugin probe (watcher, from +60 s, every 5 s): finds the object by its first word (vtable), logs `+0x68` and its name read
from the game's table whenever it changes.

## Run 448 (artifact CI 448, commit d8a398b, probe_login) — console log

Read in the log: BAM state 13 at +48682 ms; watcher +60034 ms; **+60267 ms `login manager 0x1045ee8550: state +0x68 = 0 (Idle)`**;
no change logged until the last line (+191492 ms). Load screen unchanged. The name came from the game's table, so the
object, the field and the table are consistent (`validé console` for this read path).

Deduced: the login state machine never leaves `Idle` in our flow (the splash front-end that would start it is left when our
level request runs). The "Chargement..." panel is not waiting on a `WaitFor*Login` state.
