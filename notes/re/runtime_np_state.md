# NP (PSN) platform layer: sign-in state checks

Date: 2026-10-09. Static, read-only (Ghidra MCP). Confidence: `sûr` for the call graph below, `probable` for the meaning of values.
Context: `runtime_platform_user_error.md`, `runtime_login_flow.md`. Test result that led here: with the fake id
(`patch_np`) the platform id cache is `0x52534b41` (logged), the error dialog stays the same.

## Imports (Ghidra stub addresses) and callers

| Import | Stub | Callers |
|---|---|---|
| `sceNpGetState` | `0x0ad906e0` | `FUN_04d92530`, `FUN_04ff9c80`, `FUN_058839f0` |
| `sceNpGetNpId` | `0x0ad906b0` | `FUN_04d92530` |
| `sceNpGetOnlineId` | `0x0ad906c0` | `FUN_04d8fc20` |
| `sceNpGetAccountIdA` | `0x0ad90690` | 11 callers (see `runtime_platform_user_error.md`), incl. `FUN_04d8fc20`, `FUN_075361b0` |
| `sceNpCheckNpAvailabilityA` | `0x0ad90620` | `FUN_04d914a0` (called from `FUN_04d92530` and `FUN_04d8fc20`) |
| `sceNpAuthGetAuthorizationCodeV3` | `0x0ad90530` | `FUN_04d91300`, `FUN_04ff9ed0` (x2) |
| `sceNpRegisterStateCallbackA` | `0x0ad90720` | `FUN_04d8efe0` |
| `sceNpCheckPlus` | `0x0ad90640` | `FUN_04d90c00`, `FUN_07541080` |

## The platform layer (`FUN_04d8fc20`, `FUN_04d92530`)

- `FUN_04d8fc20(fourcc, user, out, size)` is a **query dispatcher keyed by a four-character code** over a manager
  `[0x0d1c9ec8]` with one 0x178-byte record per local user (4 users). Examples: `'npst'` (0x6e707374) returns the NP state
  `[mgr + 0xd0 + user*0x178]`; `'soid'` (online id, calls `sceNpGetOnlineId`), `'acct'` (account id, calls `sceNpGetAccountIdA`),
  `'npid'`, `'gtag'`, `'mask'`, `'iind'`... Several of them return `0xfffffff2` unless `[+0xd0] == 2`.
- `FUN_04d92530(mgr, user)` is the per-user refresh: `sceNpGetState(userId, &state)` stored at `[+0xd0]`; **only if the call
  returns 0 and the state is 2** (SCE_NP_STATE_SIGNED_IN, `probable`) does it call `sceNpGetNpId`,
  `sceNpCreateAsyncRequest` + `FUN_04d914a0` (`sceNpCheckNpAvailabilityA`) and the parental-control query.
- `FUN_02d74fd0` (error mapper) treats `0xcee604ea` and `0xfe805cdb` specially and otherwise asks `FUN_04d8fc20('onln'...)`
  ("Network is inoperable." if 0).

## Consequence

For a local account without PSN the NP state is not "signed in" (not 2). The fake account id passes the check of
`rs_platform_user_id_check` but the layer still considers the user signed out, so the later steps (availability check, auth
code, ID3, Blaze) cannot succeed. To fake sign-in one would have to stub `sceNpGetState` (state 2), `sceNpGetNpId`,
`sceNpGetOnlineId`, `sceNpCreateAsyncRequest`/`sceNpCheckNpAvailabilityA`/`sceNpPollAsync`, then the authorization code, i.e. most of
the NP API, and still hit the EA servers. This supports skipping the login manager instead (option B/A in `runtime_login_flow.md`).

Not verified: which of these paths the failing dialog actually comes from (the dialog code is not known after `patch_np`).
