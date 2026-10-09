# Platform user error on the offline boot (user-reported dialog)

Date: 2026-10-09. Reported on the console (FW 11.50, backported 1.25, PSN disconnected), dialog text:
"Impossible de se connecter. Connecte-toi à ton compte PlayStation Network. Consulte ea.com/unable-to-connect
[ -1791576866 ]", error code **3471181034**.

## Codes

| Value | Hex | Where it is in the eboot |
|---|---|---|
| 3471181034 (`0xcee604ea`) | `0xcee604ea` | immediate at Ghidra `0x0419276b` (inside `rs_platform_user_id_check`), `0x02d7509e` (inside `FUN_02d74fd0`, compared as `-0x3119fb16`), `0x0374d982` (no function), data `0x0ae7ec78` |
| -1791576866 | `0x9536b4de` | **no immediate found** (computed or from another layer). Unknown. |

## `rs_platform_user_id_check` — `0x041913d0` — confidence `probable`

Renamed from `FUN_041913d0` in Ghidra, with a comment. Only reference: a vtable slot (`0x0c665b88`, DATA), so it is a virtual method.

- Builds the error with code `0xcee604ea` and text
  **"No local platform user id. Check your platform user has online enabled?"** (string `0x0aea2b66`) when:
  the system lookup `FUN_02d730e0(0xbf0f9789)` succeeded, a local user exists (via the user service `[0x0d0ef678]`, vtable `+0x168`),
  but the platform user id equals the null sentinel `[0x0d3938b0]`.
- Neighbouring failures in the same function (code `0xc5365a61`, already known): "Failed to start netconn", "No platform user",
  "No permissions manager", "Invalid user data index". Code `0x6a9875d4`: "No local user paired with a controller".
- `FUN_02d74fd0` treats `0xcee604ea` and `0xfe805cdb` ("Network is inoperable.") specially: other codes make it query the network
  state (`FUN_04d8fc20(0x6f6e6c6e)`).

## Where the platform id comes from (found 2026-10-09, Ghidra)

- `rs_dingo_login_manager_ctor` (`0x041899f0`, renamed from `FUN_041899f0`, `probable`): constructs the login manager
  (`"dingo_login_manager"`) and its authenticators: `"ID3Authenticator"`, **`"Platform"`** (its object has the vtable whose slot is
  `rs_platform_user_id_check`, `0x0c665b88`), `"Blaze"` (EA). So `rs_platform_user_id_check` is the Platform authenticator step.
- `FUN_075361b0(handle)` returns the platform user id holder. For a user handle of type hash `0xbf0f9789` it gets the local user
  from the user service (`[0x0d0ef678]`, vtable `+0x168`), calls **`sceNpGetAccountIdA(userId, &id)`**; on failure
  (`!= 0`, expected for a local account without PSN) it falls back to a table lookup and finally to the null sentinel
  `DAT_0d3938a8 + 8` = `[0x0d3938b0]`. The id is cached in `_DAT_0d3937b0`.
  `rs_platform_user_id_check` then compares with `[0x0d3938b0]` and raises `0xcee604ea`.
- `sceNpGetAccountIdA` import stub: Ghidra **`0x0ad90690`** (`ff 25 ba bc c8 01` + `cc` padding, 16-byte slot), 11 callers:
  `FUN_04d8fc20`, `FUN_07537030`, `FUN_075361b0`, `FUN_05882a30`, `FUN_054fb200`, `FUN_054fe330`, `FUN_07513520`,
  `FUN_07513b70`, `FUN_0751a0c0`, `FUN_075371b0`, `FUN_07532bc0`.
- PC equivalent: `Extension/Boot/offline_steam.cpp` answers `BLoggedOn` = true, a fixed `GetSteamID`, and fake auth tickets.

## Idea (not implemented)

Make `sceNpGetAccountIdA` succeed with a fixed fake account id (write `*rsi = ID; return 0`). Fits in the 16-byte stub slot
(`48 c7 06 <imm32> 31 c0 c3`, 10 bytes). Open questions: the stub has 11 callers (all would see the fake id, including
`FUN_04d8fc20`, the network-state check); the next authenticators (`ID3Authenticator`, `Blaze`) will still need the EA servers.

## What it means (not proven)

The game could not get a **platform (PSN) account id** for the current console user, which is expected with the PSN
disconnected or with a local account that has no NP account. Hypothesis only: if the id comes from the system
(NP account id), a plugin may have to provide a fixed local id for the offline mode. Not checked: where the id is read,
who calls this method, and whether ReSkate's PC equivalent (Steam id) has an `addr::` entry.

Status: `probable` for the function and the meaning of `0xcee604ea`; `à vérifier` for everything else. No hook written.
