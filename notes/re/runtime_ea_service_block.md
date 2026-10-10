# ReSkate `ea_service_block` (new in v2.0.2) and what it implies for the PS4 login

Source: `reference/ReSkate` v2.0.2 (`8452f88`), `Extension/Boot/ea_service_block.{h,cpp}` + test `Test/ea_service_block_tests.cpp`. Read-only, 2026-10-10.

## What it does (PC)

- Hooks the Windows name resolvers in `ws2_32.dll` (`getaddrinfo` A/W, `GetAddrInfoEx` A/W, `gethostbyname`) with ReSkate's own hook API.
- A lookup for `ea.com`, `tnt-ea.com` or any sub-domain (ASCII case ignored, trailing dot ignored) fails exactly like a missing name
  (`WSAHOST_NOT_FOUND`, result pointer set to null). Address literals are not matched ("Skate.exe reaches EA by name only").
  `dingo-dev-assets.akamaized.net` (fast-travel artwork CDN) is deliberately left alone.
- "Always on". It does not fake any login, token or account: it only makes every EA service unreachable, "no error reports,
  telemetry or remote configuration". `client_tick.cpp` also sets `EadpErrorsData.DisableAllEventsReporting=1`,
  `EnableReportCrashes=0`, `AutoSendEventFromPersistence=0`.

## Consequence for our analysis

- On PC the login is **not simulated**: it is allowed to start and fail at the DNS step. The failure then reaches the same
  "session join failed" screen that `menu_entry_hook.cpp` replaces by loading the local menu level. So the PC chain is
  *block the network → login fails → hook the failure screen → queue the local level*.
- That matches what we see on the PS4 (login errors, then "Impossible de rejoindre la session sélectionnée"), and means the target on the PS4
  is the same last step: react to the failure screen (`rs_menu_expression` / `execute`, header found in memory), not the login.
- The PS4 side of the block would be the resolver in `libSceNet` (`sceNetResolverStartNtoa` and relatives); not looked at.
  It would also serve the project rule that the plugin never contacts EA or PSN. Status: idea, `à vérifier` (the PS4 eboot's import list was not checked for the resolver).
