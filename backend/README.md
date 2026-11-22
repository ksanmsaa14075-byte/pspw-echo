# OrbiSkate backend

Go, standard library plus `modernc.org/sqlite` (pure Go, no cgo) and `x/crypto/argon2`. Three parts in one process:

- **Accounts** (SQLite, argon2id, bearer tokens): `POST /v1/register`, `/v1/login`, `/v1/logout`, `GET /v1/me`.
- **Console pairing** (device flow, in memory) and a **web page** at `GET /` (register / log in, then enter the console's code).
- **Sessions** (in memory): `GET/POST /v1/sessions`, `GET /v1/sessions/{id}`, `POST /v1/sessions/{id}/join|leave|kick|close|map|mods`.
  Join and create return a relay ticket.
- **UDP relay** (TURN-like, game traffic only): header format in `relay.go`. Auth is a 60 s HMAC ticket; no per-packet crypto.

Load design: the relay hot path takes one session read lock and one lock-free map lookup, no allocation per packet.
Several readers share one socket (one per CPU), 4 MiB socket buffers, per-peer token buckets (`PEER_PPS`, `PEER_BPS`).
Ceiling: one process, one socket. Past that, shard sessions over several instances (ticket carries the session id).
Datagrams are capped at 1500 bytes: the game transport must fragment ReSkate's larger packets itself.

## API

| Route | Auth | Reply |
|---|---|---|
| `POST /v1/register`, `/v1/login` `{name, password}` | none, 10/min/IP; register also 5/hour/IP + captcha | `{token, account}`; names `[A-Za-z0-9_-]`, 3-20, start/end alphanumeric |
| `POST /v1/logout`, `GET /v1/me` | Bearer | |
| `POST /v1/device/code` | none, 10/min/IP | `{code, device_secret, expires_in: 600, interval: 3}` |
| `POST /v1/device/poll` `{device_secret}` | none | `202 {status:"pending"}`, `200 {token, account}` once (365-day token), `410` expired or unknown |
| `POST /v1/device/approve` `{code}` | Bearer (web user) | `200`, or `404` unknown/expired/used code; 8 tries/min per account and per IP |
| `GET/POST /v1/sessions`, `POST /v1/sessions/{id}/join\|leave` | Bearer | see `hub.go`; a session name goes through the same filter as a registration (`400 name_not_allowed`) |
| `GET /v1/sessions/{id}` | Bearer, member | `{session, members: [{slot, name, host, connected}]}`; `403 not_member` |
| `POST /v1/sessions/{id}/kick` `{slot}` | Bearer, host | relay EVENT 3 to the player, who cannot join that session again (`403 kicked`) |
| `POST /v1/sessions/{id}/ban` `{slot}` (or `kick` with `ban:true`) | Bearer, host | kick + the account is listed; `403 banned_from_session` on join |
| `GET /v1/sessions/{id}/bans` | Bearer, host | `{bans: [{account_id, name}]}` |
| `POST /v1/sessions/{id}/unban` `{account_id}` | Bearer, host | `404 not_banned` if not listed; also lifts the kick |
| `POST /v1/sessions/join-by-code` `{code, password?}` | Bearer | same reply as join; `session.code` is 6 symbols (alphabet without 0/O/1/I), unique among open sessions; `404 no_session` |
| `GET /v1/favorites` | Bearer | `{favorites: [{id, name, session_id}]}` (`session_id` 0 = not hosting); session entries gain `host_id` and `code` |
| `POST`/`DELETE /v1/favorites/{host_account_id}` | Bearer | `{ok}`; `404 no_account` on unknown account; stored in SQLite |
| `POST /v1/sessions/{id}/invite` `{account_id}` | Bearer, member | `{ok}`; target must be an accepted friend. `403 not_member`, `400 self`, `404 no_account`, `400 not_friend`, `403 banned_from_session`, `409 already_in`, `429 rate_limited` (10/min per caller); re-inviting the same (caller, target, session) refreshes the pending one. Never reveals the password |
| `GET /v1/invites` | Bearer | `{invites: [{id, from, session_id, session}]}`: pending invites, each returned once then removed; in memory, 5 min TTL, max 10 per target, dropped when the session is gone |
| `GET /v1/friends` | Bearer | `{friends: [{id, name, status}]}`, status `friends`, `incoming` or `outgoing`; max 100 entries per account |
| `POST /v1/friends/{account_id}` | Bearer | `{status: "pending"\|"friends"}` (friends once both asked); `404 no_account`, `400 self`, `400 friends_full` |
| `DELETE /v1/friends/{account_id}` | Bearer | `{ok}`: removes the friendship or cancels/declines a request |
| `POST /v1/me/tag` `{color: "RRGGBB", hidden}` | Bearer, creator | `{ok}`; `403 not_creator`, `400 bad_color`. `/v1/me` and login gain `tag_color`, `tag_hidden`; session members gain `id` and `tag_color`; hidden: member `tag` and `tag_color` are `""`. Removing the creator tag clears the style |
| `POST /v1/sessions/{id}/close` | Bearer, host | relay EVENT 4 to everyone, session removed |
| `POST /v1/sessions/{id}/map` `{destination, name?}` | Bearer, host | the map the host is on (travel destination id, shown name); relay EVENT 5 to the guests, who read `session.destination` back and travel there |
| `POST /v1/sessions/{id}/mods` `{mods: [{id, version}]}` | Bearer, host | the host's enabled mods (catalog id = `mods.json` folder name, `[A-Za-z0-9_.+-]`, 32 at most, 2 KiB of JSON); relay EVENT 6 to the guests, who read `session.mods` back (members only, not in the list) and install the missing ones. `400 bad_mod`, `400 too_many_mods` |
| `GET /` | none | the web page (single file `page.html`, CSP by hash, no external asset) |
| `GET /sessionbrowser`, `/sessionbrowser.json` | none | public session list (page that polls the JSON every 5 s) |
| `GET /healthz` | none | |

## Pairing a console

1. The plugin calls `/v1/device/code` and shows the 6-character code (alphabet without 0/O/1/I) in the log and as a PS4 notification.
2. The player opens the site, registers or logs in (token kept in the browser's `localStorage`), types the code in "Link a console".
3. The console polls every `interval` seconds, receives its token once and stores it in `/data/OrbiSkate/online.token`.
   The same account can pair several consoles. Codes and secrets live in memory only (secret stored as SHA-256): a restart just invalidates pending codes.

```bash
make test    # go vet + go test -race (API + relay on loopback)
make dist    # static dist/orbiskate-backend-linux-amd64
make run
```

## Deployment (Calagopus / Pterodactyl, Nginx Proxy Manager)

1. Upload `dist/orbiskate-backend-linux-amd64` where `BINARY_URL` points (default: `orbiskate-assets` raw URL).
2. Import `egg-orbiskate-backend.json`. Give the server two allocations: primary = HTTP (`SERVER_PORT`), second = UDP `RELAY_PORT`.
3. Nginx Proxy Manager: proxy host `api.orbiskate.interverti.fr` → node IP : primary allocation, TLS on, `TRUST_PROXY=1`.
4. The relay is UDP and goes straight to the node: open `RELAY_PORT/udp` and make `PUBLIC_HOST` resolve to the node, not to NPM
   (or add an NPM UDP stream). Check with the plugin log line `online: relay ping`.

Settings are environment variables, see `config.go`. Data (`data/orbiskate.db`, `data/relay.key`) must persist.

## HTTPS only

With `TRUST_PROXY=1` the API refuses any request that lacks `X-Forwarded-Proto: https` (`403 https_only`), so the node's raw
HTTP port serves nothing in clear text. Nginx Proxy Manager sets that header. To also hide the port itself, bind the HTTP
allocation to `127.0.0.1` in Calagopus (allocation IP) or firewall it; the relay UDP port must stay public.

## Sign-up protection

`POST /v1/register` needs `cap_token`: a solved [Cap](https://trycap.dev) widget (self-hosted instance). Only the web page shows the widget; the server
verifies the token with `POST <CAP_ENDPOINT>/siteverify {secret, response}` (single use). Set `CAP_ENDPOINT=https://cap.lbxmb.fr/<site key>` and `CAP_SECRET`.
Unset, or Cap unreachable: sign-ups are refused (`503 captcha_unavailable`), logins keep working. The consoles never register, they pair with the web account.
The page loads `cap-widget@0.1.58` from jsDelivr and the CSP allows jsDelivr and the Cap origin.
Also: a hidden `website` field that must stay empty (honeypot), 5 sign-ups/hour/IP, and names matching the slur/insult list in `moderation.go`
are refused (`400 name_not_allowed`; leet-decoded, separators stripped; checked at registration only).
Set `PROXYCHECK_KEY` to also refuse VPN/proxy IPs (`403 proxy_blocked`) through proxycheck.io: off by default because it sends the registering IP to
that service; it fails open on errors.

Session list entries carry `"names":"host,alice,bob"` (players, host first, under 250 bytes). Accounts have a `tag` (`""` or `"creator"`, shown as
`tag` in `/v1/me` and in the `members` of `GET /v1/sessions/{id}`). Set `ADMIN_ACCOUNTS=name1,name2` and those accounts can sign in on `/admin`
(`403` when empty) to search accounts, set/remove the tag and ban/unban (`GET /v1/admin/accounts?q=`, `POST /v1/admin/accounts/{id}/tag {"tag":"creator"|""}`,
`POST /v1/admin/accounts/{id}/ban {"banned":bool}`).
