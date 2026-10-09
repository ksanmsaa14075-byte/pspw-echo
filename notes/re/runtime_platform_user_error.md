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

## What it means (not proven)

The game could not get a **platform (PSN) account id** for the current console user, which is expected with the PSN
disconnected or with a local account that has no NP account. Hypothesis only: if the id comes from the system
(NP account id), a plugin may have to provide a fixed local id for the offline mode. Not checked: where the id is read,
who calls this method, and whether ReSkate's PC equivalent (Steam id) has an `addr::` entry.

Status: `probable` for the function and the meaning of `0xcee604ea`; `à vérifier` for everything else. No hook written.
