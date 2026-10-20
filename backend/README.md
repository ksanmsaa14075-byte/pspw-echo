# OrbiSkate backend

Go, standard library plus `modernc.org/sqlite` (pure Go, no cgo) and `x/crypto/argon2`. Three parts in one process:

- **Accounts** (SQLite, argon2id, bearer tokens): `POST /v1/register`, `/v1/login`, `/v1/logout`, `GET /v1/me`.
- **Sessions** (in memory): `GET/POST /v1/sessions`, `POST /v1/sessions/{id}/join|leave`. Join and create return a relay ticket.
- **UDP relay** (TURN-like, game traffic only): header format in `relay.go`. Auth is a 60 s HMAC ticket; no per-packet crypto.

Load design: the relay hot path takes one session read lock and one lock-free map lookup, no allocation per packet.
Several readers share one socket (one per CPU), 4 MiB socket buffers, per-peer token buckets (`PEER_PPS`, `PEER_BPS`).
Ceiling: one process, one socket. Past that, shard sessions over several instances (ticket carries the session id).
Datagrams are capped at 1500 bytes: the game transport must fragment ReSkate's larger packets itself.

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
