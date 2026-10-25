# Notification icon (`sceKernelSendNotificationRequest`)

The OrbiSkate toasts at load carry our logo through `OrbisNotificationRequest.iconUri` (`useIconImageUri = 1`).
ShellUI, not the game, loads that icon, which is where every attempt so far broke.

## What does not work

| What was tried | Result |
| --- | --- |
| `/data/OrbiSkate/orbiskate.png` (plain path) | blue square (d26d9e2, Oct 18) |
| `https://…/orbiskate.png` from `orbiskate-assets` (1.3 MB, 1254 x 1254) | kept as the remote fallback (fea2e25, Oct 18) |
| `http://127.0.0.1:47821/orbiskate.png`, served by the plugin (built-in 256 x 256, 53 KB) | server never started (f1f3f89, Oct 24) |

## The loopback server

`src/plugin/logo.c` serves the built-in `assets/orbiskate_icon.png` on port 47821, because ShellUI only takes an
http(s) URL. Run 2026-10-25 17:12 (plugin built 17:12:09), console log:

```
OrbiSkate: logo: cannot serve the icon on 127.0.0.1:47821 (0x8041010d)
OrbiSkate: notification rc=0 icon http://127.0.0.1:47821/orbiskate.png
```

`0x8041010d` is `SCE_NET_ERROR_EACCES` (libSceNet error space = EACCES), so the listen side is refused:
`sceNetSocket`/`sceNetBind` addressed `127.0.0.1` explicitly, which the app's SceNet rejects (lo0 addresses are
probably reserved for system processes).

Current attempt: bind `INADDR_ANY` (`0.0.0.0`) on the same port, with the socket / bind / listen return codes logged
separately, and the remote `orbiskate-assets` URL as the icon when the server cannot start. Not yet tested on the
console: confidence `à vérifier`.

## Constraint to remember

Whatever the toast shows must be reachable by ShellUI, so the icon cannot come from `/data` and cannot come from a
server that the game process fails to start. A small PNG (256 x 256, a few tens of KB) on `orbiskate-assets` remains
the fallback with the fewest moving parts.
