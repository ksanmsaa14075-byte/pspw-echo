// SPDX-License-Identifier: GPL-3.0-or-later

package main

import (
	"encoding/json"
	"errors"
	"log"
	"net"
	"net/http"
	"regexp"
	"strconv"
	"strings"
	"sync"
	"time"
)

// HTTP/JSON API. Put it behind a reverse proxy for TLS (TRUST_PROXY=1).
//
//	POST /v1/register {name, password}                   -> {token, account}
//	POST /v1/login    {name, password}                   -> {token, account}
//	POST /v1/logout                                      (Bearer token)
//	GET  /v1/me                                          -> {id, name}
//	POST /v1/me/tag {color, hidden}                      creator only: tag style; 403 not_creator, 400 bad_color
//	GET  /v1/friends                                     -> {friends: [{id, name, status: friends|incoming|outgoing}]}
//	POST /v1/friends/{account_id}                        -> {status: pending|friends}; DELETE same -> {ok}
//	GET  /v1/sessions                                    -> [{id, name, map, capacity, players, locked, host}]
//	POST /v1/sessions {name, capacity, map?, password?}  -> {session, slot, relay: {host, port, ticket}}
//	POST /v1/sessions/{id}/join {password?}              -> same
//	POST /v1/sessions/{id}/leave
//	GET  /v1/sessions/{id}                               -> {session, members: [{slot, name, host, connected}]} (members only)
//	POST /v1/sessions/join-by-code {code, password?}     -> same as join
//	POST /v1/sessions/{id}/kick {slot, ban?}             (host only; the player cannot join this session again)
//	POST /v1/sessions/{id}/ban {slot}                    (host only; kick + listed in bans, "banned_from_session" on join)
//	GET  /v1/sessions/{id}/bans                          -> {bans: [{account_id, name}]} (host only)
//	POST /v1/sessions/{id}/invite {account_id}           (members; target = accepted friend) -> {ok}; GET /v1/invites -> {invites: [{id, from, session_id, session}]} (once each, 5 min, memory only)
//	POST /v1/sessions/{id}/unban {account_id}            (host only)
//	GET  /v1/favorites                                   -> {favorites: [{id, name, session_id}]} (session_id 0: not hosting)
//	POST /v1/favorites/{host_account_id}, DELETE same    -> {ok}
//	POST /v1/sessions/{id}/close                         (host only; everyone leaves)
//	POST /v1/sessions/{id}/map {destination, name?}      (host only; the map the host is on, guests follow)
//	POST /v1/sessions/{id}/mods {mods: [{id, version}]}  (host only; its enabled mods, guests install the missing ones)
//	POST /v1/device/code                                 -> {code, device_secret, expires_in, interval}
//	POST /v1/device/poll {device_secret}                 -> 202 pending | 200 {token, account} | 410
//	POST /v1/device/approve {code}                       (Bearer token of a web user)
//	GET  /                                               web page: sign in, pair a console
//	GET  /sessionbrowser, /sessionbrowser.json           public session list (page, JSON)
//	GET  /admin                                          admin dashboard (403 unless ADMIN_ACCOUNTS is set)
//	GET  /v1/admin/accounts?q=                           -> {accounts: [{id, name, tag, banned}]} (admin)
//	POST /v1/admin/accounts/{id}/tag {tag}               tag "creator" or "" (admin)
//	POST /v1/admin/accounts/{id}/ban {banned}            (admin)
//	GET  /healthz
const maxBody = 4096

var colorRe = regexp.MustCompile(`^[0-9A-Fa-f]{6}$`)

type API struct {
	cfg         Config
	auth        *Auth
	hub         *Hub
	relayPort   int
	authLimit   *limiter
	generalLim  *limiter
	approveLim  *limiter
	registerLim *limiter
	cap         *capCheck
	proxy       *proxyCheck
	devices     *Devices
}

// limiter counts hits per key in fixed windows.
type limiter struct {
	mu    sync.Mutex
	hits  map[string]int
	limit int
}

func newLimiter(limit int, window time.Duration) *limiter {
	l := &limiter{hits: map[string]int{}, limit: limit}
	go func() {
		for range time.Tick(window) {
			l.mu.Lock()
			clear(l.hits)
			l.mu.Unlock()
		}
	}()
	return l
}

func (l *limiter) hit(key string) error {
	l.mu.Lock()
	defer l.mu.Unlock()
	l.hits[key]++
	if l.hits[key] > l.limit {
		return &apiError{http.StatusTooManyRequests, "rate_limited"}
	}
	return nil
}

func newAPI(cfg Config, auth *Auth, hub *Hub, relayPort int) *API {
	return &API{cfg, auth, hub, relayPort, newLimiter(10, time.Minute), newLimiter(240, time.Minute), newLimiter(8, time.Minute), newLimiter(5, time.Hour), &capCheck{cfg.CapEndpoint, cfg.CapSecret}, &proxyCheck{key: cfg.ProxyCheckKey, cache: map[string]proxyVerdict{}}, newDevices()}
}

func reply(w http.ResponseWriter, status int, body any) {
	var data []byte
	if raw, ok := body.([]byte); ok {
		data = raw
	} else {
		data, _ = json.Marshal(body)
	}
	w.Header().Set("Content-Type", "application/json")
	w.WriteHeader(status)
	w.Write(data)
}

func (a *API) clientIP(r *http.Request) string {
	if a.cfg.TrustProxy {
		if f := r.Header.Get("X-Forwarded-For"); f != "" {
			return strings.TrimSpace(f[strings.LastIndex(f, ",")+1:]) // the hop our own proxy appended
		}
	}
	host, _, _ := net.SplitHostPort(r.RemoteAddr)
	return host
}

func (a *API) relayHost(r *http.Request) string {
	if a.cfg.PublicHost != "" {
		return a.cfg.PublicHost
	}
	if host, _, err := net.SplitHostPort(r.Host); err == nil {
		return host
	}
	return r.Host
}

func readBody(w http.ResponseWriter, r *http.Request, v any) error {
	dec := json.NewDecoder(http.MaxBytesReader(w, r.Body, maxBody))
	if err := dec.Decode(v); err != nil && err.Error() != "EOF" { // an empty body is an empty object
		var tooBig *http.MaxBytesError
		if errors.As(err, &tooBig) {
			return &apiError{http.StatusRequestEntityTooLarge, "too_large"}
		}
		return &apiError{http.StatusBadRequest, "bad_json"}
	}
	return nil
}

type handler func(w http.ResponseWriter, r *http.Request, acc Account, token string) error

func (a *API) wrap(needAuth, strict bool, h handler) http.HandlerFunc {
	return func(w http.ResponseWriter, r *http.Request) {
		err := a.generalLim.hit(a.clientIP(r))
		if err == nil && strict {
			err = a.authLimit.hit(a.clientIP(r))
		}
		var acc Account
		var token string
		if err == nil && needAuth {
			tok, ok := strings.CutPrefix(r.Header.Get("Authorization"), "Bearer ")
			if acc, ok = a.auth.Authenticate(tok); ok {
				token = tok
			} else {
				err = &apiError{http.StatusUnauthorized, "unauthorized"}
			}
		}
		if err == nil {
			err = h(w, r, acc, token)
		}
		if err == nil {
			return
		}
		var ae *apiError
		switch {
		case errors.As(err, &ae):
			reply(w, ae.Status, map[string]string{"error": ae.Code})
		case errors.Is(err, errBusy):
			reply(w, http.StatusServiceUnavailable, map[string]string{"error": "busy"})
		default:
			log.Printf("%s %s: %v", r.Method, r.URL.Path, err)
			reply(w, http.StatusInternalServerError, map[string]string{"error": "internal"})
		}
	}
}

type credentials struct {
	Name, Password string
	CapToken       string `json:"cap_token"` // register: solved Cap widget
	Website        string // register: honeypot, humans never see it
}

func (a *API) credentials(w http.ResponseWriter, r *http.Request) (credentials, error) {
	var c credentials
	if err := readBody(w, r, &c); err != nil {
		return c, err
	}
	if !validName(c.Name) || !validPassword(c.Password) {
		return c, &apiError{http.StatusBadRequest, "bad_credentials"}
	}
	return c, nil
}

func (a *API) joinReply(w http.ResponseWriter, r *http.Request, status int, j *Joined) {
	reply(w, status, map[string]any{"session": j.Session, "slot": j.Slot, "relay": map[string]any{
		"host": a.relayHost(r), "port": a.relayPort, "ticket": j.Ticket}})
}

func (a *API) Handler() http.Handler {
	mux := http.NewServeMux()
	mux.HandleFunc("GET /healthz", func(w http.ResponseWriter, r *http.Request) {
		s, p := a.hub.Counts()
		reply(w, 200, map[string]any{"ok": true, "sessions": s, "players": p})
	})
	session := func(status int, tok string, acc Account) map[string]any {
		return map[string]any{"token": tok, "account": acc}
	}
	mux.HandleFunc("POST /v1/register", a.wrap(false, true, func(w http.ResponseWriter, r *http.Request, _ Account, _ string) error {
		c, err := a.credentials(w, r)
		if err != nil {
			return err
		}
		if c.Website != "" {
			return &apiError{http.StatusBadRequest, "bad_challenge"}
		}
		if badName(c.Name) {
			return &apiError{http.StatusBadRequest, "name_not_allowed"}
		}
		switch ok, err := a.cap.verify(c.CapToken); {
		case errors.Is(err, errCaptchaDown):
			return &apiError{http.StatusServiceUnavailable, "captcha_unavailable"}
		case !ok:
			return &apiError{http.StatusBadRequest, "bad_challenge"}
		}
		if a.proxy.isProxy(a.clientIP(r)) {
			return &apiError{http.StatusForbidden, "proxy_blocked"}
		}
		if err := a.registerLim.hit(a.clientIP(r)); err != nil { // ponytail: fixed window per IP; NAT/CGNAT users share it
			return err
		}
		tok, acc, err := a.auth.Register(c.Name, c.Password)
		if errors.Is(err, errNameTaken) {
			return &apiError{http.StatusConflict, "name_taken"}
		}
		if err != nil {
			return err
		}
		reply(w, http.StatusCreated, session(201, tok, acc))
		return nil
	}))
	mux.HandleFunc("POST /v1/login", a.wrap(false, true, func(w http.ResponseWriter, r *http.Request, _ Account, _ string) error {
		c, err := a.credentials(w, r)
		if err != nil {
			return err
		}
		tok, acc, err := a.auth.Login(c.Name, c.Password)
		switch {
		case errors.Is(err, errBadCreds):
			return &apiError{http.StatusUnauthorized, "wrong_credentials"}
		case errors.Is(err, errBanned):
			return &apiError{http.StatusForbidden, "banned"}
		case err != nil:
			return err
		}
		reply(w, 200, session(200, tok, acc))
		return nil
	}))
	mux.HandleFunc("POST /v1/logout", a.wrap(true, false, func(w http.ResponseWriter, r *http.Request, acc Account, tok string) error {
		a.hub.Leave(acc.ID)
		a.auth.Logout(tok)
		reply(w, 200, map[string]bool{"ok": true})
		return nil
	}))
	mux.HandleFunc("GET /v1/me", a.wrap(true, false, func(w http.ResponseWriter, r *http.Request, acc Account, _ string) error {
		acc.Tag, acc.TagColor, acc.TagHidden = a.auth.store.tagStyle(acc.ID) // fresh: the token cache may be a minute old
		reply(w, 200, acc)
		return nil
	}))
	mux.HandleFunc("POST /v1/me/tag", a.wrap(true, false, func(w http.ResponseWriter, r *http.Request, acc Account, _ string) error {
		var b struct {
			Color  string
			Hidden bool
		}
		if err := readBody(w, r, &b); err != nil {
			return err
		}
		if tag, _, _ := a.auth.store.tagStyle(acc.ID); tag != "creator" {
			return &apiError{http.StatusForbidden, "not_creator"}
		}
		if !colorRe.MatchString(b.Color) {
			return &apiError{http.StatusBadRequest, "bad_color"}
		}
		if _, err := a.auth.store.setTagStyle(acc.ID, strings.ToUpper(b.Color), b.Hidden); err != nil {
			return err
		}
		reply(w, 200, map[string]bool{"ok": true})
		return nil
	}))
	mux.HandleFunc("GET /v1/friends", a.wrap(true, false, func(w http.ResponseWriter, r *http.Request, acc Account, _ string) error {
		rows, err := a.auth.store.friends(acc.ID)
		if err != nil {
			return err
		}
		reply(w, 200, map[string]any{"friends": rows})
		return nil
	}))
	mux.HandleFunc("POST /v1/friends/{id}", a.wrap(true, false, func(w http.ResponseWriter, r *http.Request, acc Account, _ string) error {
		other, err := strconv.ParseUint(r.PathValue("id"), 10, 32)
		if err != nil {
			return &apiError{http.StatusNotFound, "no_account"}
		}
		if uint32(other) == acc.ID {
			return &apiError{http.StatusBadRequest, "self"}
		}
		status, ok, err := a.auth.store.requestFriend(acc.ID, uint32(other))
		switch {
		case errors.Is(err, errFriendsFull):
			return &apiError{http.StatusBadRequest, "friends_full"}
		case err != nil:
			return err
		case !ok:
			return &apiError{http.StatusNotFound, "no_account"}
		}
		reply(w, 200, map[string]string{"status": status})
		return nil
	}))
	mux.HandleFunc("DELETE /v1/friends/{id}", a.wrap(true, false, func(w http.ResponseWriter, r *http.Request, acc Account, _ string) error {
		other, err := strconv.ParseUint(r.PathValue("id"), 10, 32)
		if err != nil {
			return &apiError{http.StatusNotFound, "no_account"}
		}
		a.auth.store.removeFriend(acc.ID, uint32(other))
		reply(w, 200, map[string]bool{"ok": true})
		return nil
	}))
	mux.HandleFunc("GET /v1/sessions", a.wrap(true, false, func(w http.ResponseWriter, r *http.Request, _ Account, _ string) error {
		reply(w, 200, a.hub.List())
		return nil
	}))
	mux.HandleFunc("POST /v1/sessions", a.wrap(true, false, func(w http.ResponseWriter, r *http.Request, acc Account, _ string) error {
		var b struct {
			Name     string
			Capacity int
			Map      string
			Password string
		}
		if err := readBody(w, r, &b); err != nil {
			return err
		}
		j, err := a.hub.Create(acc, b.Name, b.Capacity, b.Map, b.Password)
		if err != nil {
			return err
		}
		a.joinReply(w, r, http.StatusCreated, j)
		return nil
	}))
	mux.HandleFunc("POST /v1/sessions/join-by-code", a.wrap(true, false, func(w http.ResponseWriter, r *http.Request, acc Account, _ string) error {
		var b struct{ Code, Password string }
		if err := readBody(w, r, &b); err != nil {
			return err
		}
		j, err := a.hub.JoinByCode(acc, b.Code, b.Password)
		if err != nil {
			return err
		}
		a.joinReply(w, r, 200, j)
		return nil
	}))
	mux.HandleFunc("POST /v1/sessions/{id}/join", a.wrap(true, false, func(w http.ResponseWriter, r *http.Request, acc Account, _ string) error {
		id, err := strconv.ParseUint(r.PathValue("id"), 10, 32)
		var b struct{ Password string }
		if err != nil {
			return &apiError{http.StatusNotFound, "no_session"}
		}
		if err := readBody(w, r, &b); err != nil {
			return err
		}
		j, err := a.hub.Join(acc, uint32(id), b.Password)
		if err != nil {
			return err
		}
		a.joinReply(w, r, 200, j)
		return nil
	}))
	mux.HandleFunc("POST /v1/sessions/{id}/leave", a.wrap(true, false, func(w http.ResponseWriter, r *http.Request, acc Account, _ string) error {
		a.hub.Leave(acc.ID)
		reply(w, 200, map[string]bool{"ok": true})
		return nil
	}))
	sessionID := func(r *http.Request) (uint32, error) {
		id, err := strconv.ParseUint(r.PathValue("id"), 10, 32)
		if err != nil {
			return 0, &apiError{http.StatusNotFound, "no_session"}
		}
		return uint32(id), nil
	}
	mux.HandleFunc("GET /v1/sessions/{id}", a.wrap(true, false, func(w http.ResponseWriter, r *http.Request, acc Account, _ string) error {
		id, err := sessionID(r)
		if err != nil {
			return err
		}
		info, members, err := a.hub.Members(acc, id)
		if err != nil {
			return err
		}
		for i := range members {
			tag, color, hidden := a.auth.store.tagStyle(members[i].ID)
			if !hidden {
				members[i].Tag, members[i].TagColor = tag, color
			}
		}
		reply(w, 200, map[string]any{"session": info, "members": members})
		return nil
	}))
	mux.HandleFunc("POST /v1/sessions/{id}/kick", a.wrap(true, false, func(w http.ResponseWriter, r *http.Request, acc Account, _ string) error {
		id, err := sessionID(r)
		if err != nil {
			return err
		}
		b := struct {
			Slot *int
			Ban  bool
		}{}
		if err := readBody(w, r, &b); err != nil {
			return err
		}
		if b.Slot == nil {
			return &apiError{http.StatusBadRequest, "bad_slot"}
		}
		if err := a.hub.Kick(acc, id, *b.Slot, b.Ban); err != nil {
			return err
		}
		reply(w, 200, map[string]bool{"ok": true})
		return nil
	}))
	mux.HandleFunc("POST /v1/sessions/{id}/ban", a.wrap(true, false, func(w http.ResponseWriter, r *http.Request, acc Account, _ string) error {
		id, err := sessionID(r)
		if err != nil {
			return err
		}
		b := struct{ Slot *int }{}
		if err := readBody(w, r, &b); err != nil {
			return err
		}
		if b.Slot == nil {
			return &apiError{http.StatusBadRequest, "bad_slot"}
		}
		if err := a.hub.Kick(acc, id, *b.Slot, true); err != nil {
			return err
		}
		reply(w, 200, map[string]bool{"ok": true})
		return nil
	}))
	mux.HandleFunc("GET /v1/sessions/{id}/bans", a.wrap(true, false, func(w http.ResponseWriter, r *http.Request, acc Account, _ string) error {
		id, err := sessionID(r)
		if err != nil {
			return err
		}
		bans, err := a.hub.Bans(acc, id)
		if err != nil {
			return err
		}
		reply(w, 200, map[string]any{"bans": bans})
		return nil
	}))
	mux.HandleFunc("POST /v1/sessions/{id}/unban", a.wrap(true, false, func(w http.ResponseWriter, r *http.Request, acc Account, _ string) error {
		id, err := sessionID(r)
		if err != nil {
			return err
		}
		b := struct {
			AccountID uint32 `json:"account_id"`
		}{}
		if err := readBody(w, r, &b); err != nil {
			return err
		}
		if err := a.hub.Unban(acc, id, b.AccountID); err != nil {
			return err
		}
		reply(w, 200, map[string]bool{"ok": true})
		return nil
	}))
	mux.HandleFunc("POST /v1/sessions/{id}/invite", a.wrap(true, false, func(w http.ResponseWriter, r *http.Request, acc Account, _ string) error {
		id, err := sessionID(r)
		if err != nil {
			return err
		}
		var b struct {
			AccountID uint32 `json:"account_id"`
		}
		if err := readBody(w, r, &b); err != nil {
			return err
		}
		err = a.hub.Invite(acc, id, b.AccountID, func() error {
			if b.AccountID == acc.ID {
				return &apiError{http.StatusBadRequest, "self"}
			}
			exists, friends := a.auth.store.friendState(acc.ID, b.AccountID)
			if !exists {
				return &apiError{http.StatusNotFound, "no_account"}
			}
			if !friends {
				return &apiError{http.StatusBadRequest, "not_friend"}
			}
			return nil
		})
		if err != nil {
			return err
		}
		reply(w, 200, map[string]bool{"ok": true})
		return nil
	}))
	mux.HandleFunc("GET /v1/invites", a.wrap(true, false, func(w http.ResponseWriter, r *http.Request, acc Account, _ string) error {
		reply(w, 200, map[string]any{"invites": a.hub.TakeInvites(acc.ID)})
		return nil
	}))
	mux.HandleFunc("GET /v1/favorites", a.wrap(true, false, func(w http.ResponseWriter, r *http.Request, acc Account, _ string) error {
		accs, err := a.auth.store.favorites(acc.ID)
		if err != nil {
			return err
		}
		type fav struct {
			ID        uint32 `json:"id"`
			Name      string `json:"name"`
			SessionID uint32 `json:"session_id"`
		}
		rows := make([]fav, len(accs))
		for i, f := range accs {
			rows[i] = fav{f.ID, f.Name, a.hub.HostedBy(f.ID)}
		}
		reply(w, 200, map[string]any{"favorites": rows})
		return nil
	}))
	hostID := func(r *http.Request) (uint32, error) {
		id, err := strconv.ParseUint(r.PathValue("host"), 10, 32)
		if err != nil {
			return 0, &apiError{http.StatusNotFound, "no_account"}
		}
		return uint32(id), nil
	}
	mux.HandleFunc("POST /v1/favorites/{host}", a.wrap(true, false, func(w http.ResponseWriter, r *http.Request, acc Account, _ string) error {
		host, err := hostID(r)
		if err != nil {
			return err
		}
		ok, err := a.auth.store.addFavorite(acc.ID, host)
		if err != nil {
			return err
		}
		if !ok {
			return &apiError{http.StatusNotFound, "no_account"}
		}
		reply(w, 200, map[string]bool{"ok": true})
		return nil
	}))
	mux.HandleFunc("DELETE /v1/favorites/{host}", a.wrap(true, false, func(w http.ResponseWriter, r *http.Request, acc Account, _ string) error {
		host, err := hostID(r)
		if err != nil {
			return err
		}
		a.auth.store.removeFavorite(acc.ID, host)
		reply(w, 200, map[string]bool{"ok": true})
		return nil
	}))
	mux.HandleFunc("POST /v1/sessions/{id}/close", a.wrap(true, false, func(w http.ResponseWriter, r *http.Request, acc Account, _ string) error {
		id, err := sessionID(r)
		if err != nil {
			return err
		}
		if err := a.hub.Close(acc, id); err != nil {
			return err
		}
		reply(w, 200, map[string]bool{"ok": true})
		return nil
	}))
	mux.HandleFunc("POST /v1/sessions/{id}/map", a.wrap(true, false, func(w http.ResponseWriter, r *http.Request, acc Account, _ string) error {
		id, err := sessionID(r)
		if err != nil {
			return err
		}
		var b struct{ Destination, Name string }
		if err := readBody(w, r, &b); err != nil {
			return err
		}
		if err := a.hub.SetMap(acc, id, b.Destination, b.Name); err != nil {
			return err
		}
		reply(w, 200, map[string]bool{"ok": true})
		return nil
	}))
	mux.HandleFunc("POST /v1/sessions/{id}/mods", a.wrap(true, false, func(w http.ResponseWriter, r *http.Request, acc Account, _ string) error {
		id, err := sessionID(r)
		if err != nil {
			return err
		}
		var b struct{ Mods []ModRef }
		if err := readBody(w, r, &b); err != nil {
			return err
		}
		if err := a.hub.SetMods(acc, id, b.Mods); err != nil {
			return err
		}
		reply(w, 200, map[string]bool{"ok": true})
		return nil
	}))
	a.deviceRoutes(mux)
	a.adminRoutes(mux)
	mux.HandleFunc("GET /{$}", a.servePage())
	mux.HandleFunc("GET /sessionbrowser", serveBrowser)
	// Public, read-only: same cached list the in-game browser gets.
	mux.HandleFunc("GET /sessionbrowser.json", func(w http.ResponseWriter, r *http.Request) {
		if err := a.generalLim.hit(a.clientIP(r)); err != nil {
			reply(w, http.StatusTooManyRequests, map[string]string{"error": "rate_limited"})
			return
		}
		reply(w, 200, a.hub.List())
	})
	mux.HandleFunc("GET /banner.png", serveBanner)
	mux.HandleFunc("/", func(w http.ResponseWriter, r *http.Request) {
		reply(w, http.StatusNotFound, map[string]string{"error": "not_found"})
	})
	// Behind the TLS proxy only: a request that did not come through it (the node's raw HTTP port) is refused.
	if a.cfg.TrustProxy {
		return http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
			if r.Header.Get("X-Forwarded-Proto") != "https" {
				reply(w, http.StatusForbidden, map[string]string{"error": "https_only"})
				return
			}
			mux.ServeHTTP(w, r)
		})
	}
	return mux
}
