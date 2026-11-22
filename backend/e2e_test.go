// SPDX-License-Identifier: GPL-3.0-or-later

package main

import (
	"bytes"
	"encoding/base64"
	"encoding/binary"
	"encoding/json"
	"net"
	"net/http"
	"net/http/httptest"
	"path/filepath"
	"strconv"
	"strings"
	"sync"
	"testing"
	"time"
)

// A real API and relay on loopback, driven like a client does.
type rig struct {
	t     *testing.T
	api   *httptest.Server
	hub   *Hub
	port  int
	dev   *Devices
	caps  int
	store *Store
}

func newRig(t *testing.T) *rig {
	cfg := loadConfig()
	cfg.PeerIdle = 2 * time.Second
	dir := t.TempDir()
	store, err := openStore(filepath.Join(dir, "db"))
	if err != nil {
		t.Fatal(err)
	}
	hub := newHub(cfg, bytes.Repeat([]byte{7}, 32))
	relay, err := listenRelay(hub, "127.0.0.1", 0)
	if err != nil {
		t.Fatal(err)
	}
	seen := map[string]bool{}
	var mu sync.Mutex
	fake := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, q *http.Request) {
		var b struct{ Secret, Response string }
		json.NewDecoder(q.Body).Decode(&b)
		mu.Lock()
		ok := q.URL.Path == "/KEY/siteverify" && b.Secret == "s3cret" && strings.HasPrefix(b.Response, "ok-") && !seen[b.Response]
		seen[b.Response] = true
		mu.Unlock()
		json.NewEncoder(w).Encode(map[string]bool{"success": ok})
	}))
	t.Cleanup(fake.Close)
	cfg.CapEndpoint, cfg.CapSecret = fake.URL+"/KEY", "s3cret"
	a := newAPI(cfg, newAuth(store, 30), hub, relay.port)
	api := httptest.NewServer(a.Handler())
	t.Cleanup(func() { api.Close(); relay.Close(); store.Close() })
	return &rig{t: t, api: api, hub: hub, port: relay.port, dev: a.devices, store: store}
}

type resp struct {
	status int
	body   map[string]any
	raw    []byte
}

func (r *rig) call(method, path string, body any, token string) resp {
	var rd bytes.Reader
	if body != nil {
		b, _ := json.Marshal(body)
		rd = *bytes.NewReader(b)
	}
	req, _ := http.NewRequest(method, r.api.URL+path, &rd)
	if token != "" {
		req.Header.Set("Authorization", "Bearer "+token)
	}
	res, err := http.DefaultClient.Do(req)
	if err != nil {
		r.t.Fatal(err)
	}
	defer res.Body.Close()
	var buf bytes.Buffer
	buf.ReadFrom(res.Body)
	out := resp{status: res.StatusCode, raw: buf.Bytes()}
	json.Unmarshal(out.raw, &out.body)
	return out
}

// regBody is a register request with a fresh captcha token the fake Cap server accepts once.
func (r *rig) regBody(name, pw string) map[string]string {
	r.caps++
	return map[string]string{"name": name, "password": pw, "cap_token": "ok-" + strconv.Itoa(r.caps)}
}

func (r *rig) register(name string) string {
	res := r.call("POST", "/v1/register", r.regBody(name, "password123"), "")
	if res.status != 201 {
		r.t.Fatalf("register %s: %d %s", name, res.status, res.raw)
	}
	return res.body["token"].(string)
}

type client struct {
	t    *testing.T
	c    *net.UDPConn
	id   uint32
	slot byte
}

func dial(t *testing.T, port int) *client {
	c, err := net.DialUDP("udp", nil, &net.UDPAddr{IP: net.ParseIP("127.0.0.1"), Port: port})
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() { c.Close() })
	return &client{t: t, c: c}
}

func hdr(typ, dst byte, id uint32) []byte {
	h := []byte{magic, typ, 0, dst, 0, 0, 0, 0}
	binary.LittleEndian.PutUint32(h[4:], id)
	return h
}

func (c *client) next(d time.Duration) ([]byte, bool) {
	c.c.SetReadDeadline(time.Now().Add(d))
	b := make([]byte, 2048)
	n, err := c.c.Read(b)
	return b[:n], err == nil
}

func (c *client) hello(res resp) {
	tk, _ := base64.RawURLEncoding.DecodeString(res.body["relay"].(map[string]any)["ticket"].(string))
	c.c.Write(append(hdr(typeHello, 0, 0), tk...))
	ack, ok := c.next(time.Second)
	if !ok || ack[1] != typeAck {
		c.t.Fatalf("no ack: %v", ack)
	}
	c.id, c.slot = binary.LittleEndian.Uint32(ack[4:]), ack[2]
}

func TestAccounts(t *testing.T) {
	r := newRig(t)
	if s := r.call("POST", "/v1/register", map[string]string{"name": "ab", "password": "longenough"}, "").status; s != 400 {
		t.Fatalf("short name: %d", s)
	}
	r.register("Alice")
	if s := r.call("POST", "/v1/register", r.regBody("alice", "whatever pw"), "").status; s != 409 {
		t.Fatalf("duplicate: %d", s)
	}
	if s := r.call("POST", "/v1/login", map[string]string{"name": "alice", "password": "wrong password"}, "").status; s != 401 {
		t.Fatalf("wrong password: %d", s)
	}
	l := r.call("POST", "/v1/login", map[string]string{"name": "alice", "password": "password123"}, "")
	tok, _ := l.body["token"].(string)
	if l.status != 200 || r.call("GET", "/v1/me", nil, tok).body["name"] != "Alice" {
		t.Fatalf("login/me failed: %d %s", l.status, l.raw)
	}
	if r.call("GET", "/v1/me", nil, "").status != 401 {
		t.Fatal("anonymous /me accepted")
	}
	r.call("POST", "/v1/logout", nil, tok)
	if r.call("GET", "/v1/me", nil, tok).status != 401 {
		t.Fatal("token valid after logout")
	}
}

func TestSessionsAndRelay(t *testing.T) {
	r := newRig(t)
	a, b, c := r.register("host1"), r.register("guest1"), r.register("guest2")
	made := r.call("POST", "/v1/sessions", map[string]any{"name": "Test room", "capacity": 2, "password": "pw"}, a)
	if made.status != 201 {
		t.Fatalf("create: %d %s", made.status, made.raw)
	}
	sid := int(made.body["session"].(map[string]any)["id"].(float64))
	path := "/v1/sessions/" + itoa(sid) + "/"
	if s := r.call("POST", path+"join", map[string]string{"password": "nope"}, b).status; s != 403 {
		t.Fatalf("wrong room password: %d", s)
	}
	joined := r.call("POST", path+"join", map[string]string{"password": "pw"}, b)
	if joined.status != 200 || joined.body["slot"].(float64) != 1 {
		t.Fatalf("join: %d %s", joined.status, joined.raw)
	}
	if e := r.call("POST", path+"join", map[string]string{"password": "pw"}, c).body["error"]; e != "session_full" {
		t.Fatalf("full room: %v", e)
	}
	list := r.call("GET", "/v1/sessions", nil, a)
	var rows []SessionInfo
	json.Unmarshal(list.raw, &rows)
	if len(rows) != 1 || rows[0].Players != 2 || !rows[0].Locked {
		t.Fatalf("list: %s", list.raw)
	}

	ca, cb := dial(t, r.port), dial(t, r.port)
	ca.hello(made)
	cb.hello(joined)
	if ev, ok := ca.next(time.Second); !ok || ev[1] != typeEvent || ev[8] != 1 || ev[9] != 1 {
		t.Fatalf("A did not hear B join: %v", ev)
	}
	if ev, ok := cb.next(time.Second); !ok || ev[1] != typeEvent || ev[9] != 0 {
		t.Fatalf("B did not hear A: %v", ev)
	}

	// Unicast and broadcast; the relay stamps the sender's slot.
	cb.c.Write(append(hdr(typeData, 0, cb.id), "hi"...))
	if got, ok := ca.next(time.Second); !ok || got[1] != typeData || got[2] != 1 || string(got[8:]) != "hi" {
		t.Fatalf("unicast: %v", got)
	}
	ca.c.Write(append(hdr(typeData, broadcast, ca.id), "all"...))
	if got, ok := cb.next(time.Second); !ok || string(got[8:]) != "all" {
		t.Fatalf("broadcast: %v", got)
	}

	// A forged peer id from another address is ignored; a ping needs no ticket and is echoed.
	evil := dial(t, r.port)
	evil.c.Write(append(hdr(typeData, 0, cb.id), "x"...))
	if got, ok := ca.next(300 * time.Millisecond); ok {
		t.Fatalf("forged packet delivered: %v", got)
	}
	evil.c.Write(append(hdr(typePing, 0, 0), "p"...))
	if got, ok := evil.next(time.Second); !ok || got[1] != typePing {
		t.Fatalf("ping: %v", got)
	}

	// Leaving frees the slot and tells the others; an empty room closes.
	r.call("POST", path+"leave", nil, b)
	if ev, ok := ca.next(time.Second); !ok || ev[1] != typeEvent || ev[8] != 2 {
		t.Fatalf("A did not hear B leave: %v", ev)
	}
	r.call("POST", path+"leave", nil, a)
	if s, _ := r.hub.Counts(); s != 0 {
		t.Fatalf("room still open: %d", s)
	}
}

func TestIdlePeerDropped(t *testing.T) {
	r := newRig(t)
	a := r.register("idler")
	made := r.call("POST", "/v1/sessions", map[string]any{"name": "Idle", "capacity": 4}, a)
	dial(t, r.port).hello(made)
	time.Sleep(2500 * time.Millisecond)
	r.hub.Sweep()
	if s, _ := r.hub.Counts(); s != 0 {
		t.Fatal("silent peer kept its session")
	}
}

func TestMembersKickClose(t *testing.T) {
	r := newRig(t)
	a, b, c := r.register("host2"), r.register("guest3"), r.register("guest4")
	made := r.call("POST", "/v1/sessions", map[string]any{"name": "Kick room", "capacity": 4}, a)
	path := "/v1/sessions/" + itoa(int(made.body["session"].(map[string]any)["id"].(float64)))
	joined := r.call("POST", path+"/join", nil, b)
	if s := r.call("GET", path, nil, c).status; s != 403 {
		t.Fatalf("outsider read the members: %d", s)
	}
	got := r.call("GET", path, nil, b)
	members, _ := got.body["members"].([]any)
	if got.status != 200 || len(members) != 2 || !members[0].(map[string]any)["host"].(bool) {
		t.Fatalf("members: %d %s", got.status, got.raw)
	}
	// The console's nametags show these names: the account names.
	if members[0].(map[string]any)["name"] != "host2" || members[1].(map[string]any)["name"] != "guest3" {
		t.Fatalf("member names: %s", got.raw)
	}
	if s := r.call("POST", path+"/kick", map[string]int{"slot": 0}, b).status; s != 403 {
		t.Fatalf("guest kicked the host: %d", s)
	}
	cb := dial(t, r.port)
	cb.hello(joined)
	if s := r.call("POST", path+"/kick", map[string]int{"slot": 1}, a).status; s != 200 {
		t.Fatalf("kick: %d", s)
	}
	if ev, ok := cb.next(time.Second); !ok || ev[1] != typeEvent || ev[8] != evKicked {
		t.Fatalf("kicked player not told: %v", ev)
	}
	if e := r.call("POST", path+"/join", nil, b).body["error"]; e != "kicked" {
		t.Fatalf("kicked player joined again: %v", e)
	}
	r.call("POST", path+"/join", nil, c)
	cc := dial(t, r.port)
	cc.hello(r.call("POST", path+"/join", nil, c)) // reconnect: same slot, fresh ticket
	if s := r.call("POST", path+"/close", nil, c).status; s != 403 {
		t.Fatalf("guest closed the session: %d", s)
	}
	if s := r.call("POST", path+"/close", nil, a).status; s != 200 {
		t.Fatalf("close: %d", s)
	}
	for {
		ev, ok := cc.next(time.Second)
		if !ok {
			t.Fatal("guest not told of the close")
		}
		if ev[1] == typeEvent && ev[8] == evClosed {
			break
		}
	}
	if s, p := r.hub.Counts(); s != 0 || p != 0 {
		t.Fatalf("closed session kept: %d sessions, %d players", s, p)
	}
}

// The host says which map it is on; guests are told (EVENT 5) and read it back from the session.
func TestHostMap(t *testing.T) {
	r := newRig(t)
	a, b := r.register("host5"), r.register("guest6")
	made := r.call("POST", "/v1/sessions", map[string]any{"name": "Map room", "capacity": 4, "map": "San Van Downtown"}, a)
	path := "/v1/sessions/" + itoa(int(made.body["session"].(map[string]any)["id"].(float64)))
	joined := r.call("POST", path+"/join", nil, b)
	if d := joined.body["session"].(map[string]any)["destination"]; d != "" {
		t.Fatalf("destination before the host said: %v", d)
	}
	cb := dial(t, r.port)
	cb.hello(joined)
	if s := r.call("POST", path+"/map", map[string]string{"destination": "location_mpr"}, b).status; s != 403 {
		t.Fatalf("guest set the map: %d", s)
	}
	if s := r.call("POST", path+"/map", map[string]string{"destination": ""}, a).status; s != 400 {
		t.Fatalf("empty destination accepted: %d", s)
	}
	if s := r.call("POST", path+"/map", map[string]string{"destination": "location_mpr", "name": "SUMR Camp"}, a).status; s != 200 {
		t.Fatalf("set map: %d", s)
	}
	if ev, ok := cb.next(time.Second); !ok || ev[1] != typeEvent || ev[8] != evMap {
		t.Fatalf("guest not told of the map change: %v", ev)
	}
	info := r.call("GET", path, nil, b).body["session"].(map[string]any)
	if info["destination"] != "location_mpr" || info["map"] != "SUMR Camp" {
		t.Fatalf("session after the map change: %v", info)
	}
	// The same map again changes nothing and tells nobody.
	r.call("POST", path+"/map", map[string]string{"destination": "location_mpr"}, a)
	if ev, ok := cb.next(300 * time.Millisecond); ok && ev[1] == typeEvent {
		t.Fatalf("event for an unchanged map: %v", ev)
	}
}

// The host publishes its enabled mods; guests are told (EVENT 6) and read them from the session, never from the list.
func TestHostMods(t *testing.T) {
	r := newRig(t)
	a, b := r.register("host7"), r.register("guest8")
	made := r.call("POST", "/v1/sessions", map[string]any{"name": "Mod room", "capacity": 4}, a)
	path := "/v1/sessions/" + itoa(int(made.body["session"].(map[string]any)["id"].(float64)))
	mods := []map[string]string{{"id": "Dingo-SuperMap", "version": "1.2.0"}, {"id": "Someone-Boards", "version": ""}}
	if s := r.call("POST", path+"/mods", map[string]any{"mods": mods}, a).status; s != 200 {
		t.Fatalf("set mods: %d", s)
	}
	joined := r.call("POST", path+"/join", nil, b)
	if !bytes.Contains(joined.raw, []byte(`"mods":[{"id":"Dingo-SuperMap","version":"1.2.0"},{"id":"Someone-Boards","version":""}]}`)) {
		t.Fatalf("join reply without the host's mods (last in session): %s", joined.raw)
	}
	cb := dial(t, r.port)
	cb.hello(joined)
	if s := r.call("POST", path+"/mods", map[string]any{"mods": mods}, b).status; s != 403 {
		t.Fatalf("guest set the mods: %d", s)
	}
	if s := r.call("POST", path+"/mods", map[string]any{"mods": []map[string]string{{"id": `x"y`}}}, a).status; s != 400 {
		t.Fatalf("bad mod id accepted: %d", s)
	}
	if s := r.call("POST", path+"/mods", map[string]any{"mods": mods[:1]}, a).status; s != 200 {
		t.Fatalf("change mods: %d", s)
	}
	if ev, ok := cb.next(time.Second); !ok || ev[1] != typeEvent || ev[8] != evMods {
		t.Fatalf("guest not told of the mods change: %v", ev)
	}
	if got := r.call("GET", path, nil, b).body["session"].(map[string]any)["mods"].([]any); len(got) != 1 {
		t.Fatalf("session mods after the change: %v", got)
	}
	r.call("POST", path+"/mods", map[string]any{"mods": mods[:1]}, a) // unchanged: nobody told
	if ev, ok := cb.next(300 * time.Millisecond); ok && ev[1] == typeEvent {
		t.Fatalf("event for unchanged mods: %v", ev)
	}
	if list := r.call("GET", "/v1/sessions", nil, b); bytes.Contains(list.raw, []byte(`"mods"`)) {
		t.Fatalf("mods in the session list: %s", list.raw)
	}
}

func itoa(n int) string { b, _ := json.Marshal(n); return string(b) }

func TestRegisterRateLimitAndNames(t *testing.T) {
	for _, n := range []string{"-ab", "ab-", "a", "_abc"} {
		if validName(n) {
			t.Errorf("%q accepted", n)
		}
	}
	for _, n := range []string{"abc", "a_b-c", "Alice99"} {
		if !validName(n) {
			t.Errorf("%q rejected", n)
		}
	}
	r := newRig(t)
	for i := 0; i < 5; i++ {
		r.register("limit" + string(rune('a'+i)))
	}
	if s := r.call("POST", "/v1/register", r.regBody("limitz", "password123"), "").status; s != 429 {
		t.Fatalf("6th register: %d, want 429", s)
	}
	if s := r.call("GET", "/sessionbrowser.json", nil, "").status; s != 200 {
		t.Fatalf("sessionbrowser.json: %d", s)
	}
}

func TestRegisterAntiBotAndModeration(t *testing.T) {
	r := newRig(t)
	body := r.regBody("goodname", "password123")
	body["website"] = "http://spam"
	if s := r.call("POST", "/v1/register", body, "").status; s != 400 {
		t.Fatalf("honeypot: %d", s)
	}
	nocap := map[string]string{"name": "goodname", "password": "password123"}
	if s := r.call("POST", "/v1/register", nocap, "").status; s != 400 {
		t.Fatalf("no captcha: %d", s)
	}
	nocap["cap_token"] = "forged"
	if s := r.call("POST", "/v1/register", nocap, "").status; s != 400 {
		t.Fatalf("forged captcha: %d", s)
	}
	ok := r.regBody("goodname", "password123")
	if s := r.call("POST", "/v1/register", ok, "").status; s != 201 {
		t.Fatalf("valid: %d", s)
	}
	if s := r.call("POST", "/v1/register", ok, "").status; s != 400 {
		t.Fatalf("replayed captcha: %d", s)
	}
	for _, n := range []string{"N1gg3r", "xX_hitl3r_Xx", "fuuuck", "sale_juif", "H3IL88"} {
		if !badName(n) {
			t.Errorf("%q allowed", n)
		}
		if s := r.call("POST", "/v1/register", r.regBody(n, "password123"), "").status; s != 400 {
			t.Errorf("%q registered: %d", n, s)
		}
	}
	for _, n := range []string{"SkaterBoy", "grindmaster", "Riwen_92"} {
		if badName(n) {
			t.Errorf("%q refused", n)
		}
	}
}

func TestSessionNameModeration(t *testing.T) {
	r := newRig(t)
	a := r.register("host2")
	if got := r.call("POST", "/v1/sessions", map[string]any{"name": "N1gg3r party", "capacity": 4}, a); got.status != 400 || got.body["error"] != "name_not_allowed" {
		t.Fatalf("slur session name: %d %s", got.status, got.raw)
	}
	if got := r.call("POST", "/v1/sessions", map[string]any{"name": "Downtown session", "capacity": 4}, a); got.status != 201 {
		t.Fatalf("valid session name: %d %s", got.status, got.raw)
	}
}

func TestRegisterClosedWithoutCap(t *testing.T) {
	cfg := loadConfig()
	a := newAPI(cfg, nil, newHub(cfg, nil), 0)
	if ok, err := a.cap.verify("ok-1"); ok || err == nil {
		t.Fatalf("unconfigured captcha passed: %v %v", ok, err)
	}
}

func TestCodeFavoritesBans(t *testing.T) {
	r := newRig(t)
	a, b := r.register("hostc"), r.register("guestc")
	made := r.call("POST", "/v1/sessions", map[string]any{"name": "Code room", "capacity": 4, "password": "pw"}, a)
	sess := made.body["session"].(map[string]any)
	code, _ := sess["code"].(string)
	id := itoa(int(sess["id"].(float64)))
	if len(code) != 6 || sess["host_id"].(float64) == 0 {
		t.Fatalf("session json: %s", made.raw)
	}
	if e := r.call("POST", "/v1/sessions/join-by-code", map[string]string{"code": code}, b).body["error"]; e != "wrong_password" {
		t.Fatalf("no password: %v", e)
	}
	if e := r.call("POST", "/v1/sessions/join-by-code", map[string]string{"code": "ZZZZZZ"}, b).body["error"]; e != "no_session" {
		t.Fatalf("unknown code: %v", e)
	}
	j := r.call("POST", "/v1/sessions/join-by-code", map[string]string{"code": strings.ToLower(code), "password": "pw"}, b)
	if j.status != 200 || j.body["relay"] == nil || j.body["slot"].(float64) != 1 {
		t.Fatalf("join by code: %d %s", j.status, j.raw)
	}
	// The list (public) never carries the code.
	if raw := r.call("GET", "/v1/sessions", nil, b).raw; strings.Contains(string(raw), code) {
		t.Fatalf("session list leaks the join code: %s", raw)
	}
	// Favorites: b follows the host a.
	hostID := itoa(int(sess["host_id"].(float64)))
	if s := r.call("POST", "/v1/favorites/"+hostID, nil, b).status; s != 200 {
		t.Fatalf("favorite: %d", s)
	}
	if s := r.call("POST", "/v1/favorites/9999", nil, b).status; s != 404 {
		t.Fatalf("unknown favorite: %d", s)
	}
	f := r.call("GET", "/v1/favorites", nil, b).body["favorites"].([]any)
	if len(f) != 1 || f[0].(map[string]any)["name"] != "hostc" || f[0].(map[string]any)["session_id"].(float64) != sess["id"].(float64) {
		t.Fatalf("favorites: %v", f)
	}
	r.call("DELETE", "/v1/favorites/"+hostID, nil, b)
	if f := r.call("GET", "/v1/favorites", nil, b).body["favorites"].([]any); len(f) != 0 {
		t.Fatalf("favorite not removed: %v", f)
	}
	// Bans.
	path := "/v1/sessions/" + id
	if s := r.call("POST", path+"/ban", map[string]int{"slot": 1}, b).status; s != 403 {
		t.Fatalf("guest banned: %d", s)
	}
	if s := r.call("POST", path+"/ban", map[string]int{"slot": 1}, a).status; s != 200 {
		t.Fatalf("ban: %d", s)
	}
	if e := r.call("POST", path+"/join", map[string]string{"password": "pw"}, b).body["error"]; e != "banned_from_session" {
		t.Fatalf("banned joined: %v", e)
	}
	if e := r.call("POST", "/v1/sessions/join-by-code", map[string]string{"code": code, "password": "pw"}, b).body["error"]; e != "banned_from_session" {
		t.Fatalf("banned joined by code: %v", e)
	}
	bans := r.call("GET", path+"/bans", nil, a).body["bans"].([]any)
	if len(bans) != 1 || bans[0].(map[string]any)["name"] != "guestc" {
		t.Fatalf("bans: %v", bans)
	}
	if s := r.call("GET", path+"/bans", nil, b).status; s != 403 {
		t.Fatalf("guest read bans: %d", s)
	}
	if s := r.call("POST", path+"/unban", map[string]any{"account_id": 9999}, a).status; s != 404 {
		t.Fatalf("unban unknown: %d", s)
	}
	r.call("POST", path+"/unban", map[string]any{"account_id": bans[0].(map[string]any)["account_id"]}, a)
	if s := r.call("POST", path+"/join", map[string]string{"password": "pw"}, b).status; s != 200 {
		t.Fatalf("unbanned join: %d", s)
	}
	// Kick with ban:true is the same as ban; closing frees the code.
	r.call("POST", path+"/kick", map[string]any{"slot": 1, "ban": true}, a)
	if e := r.call("POST", path+"/join", map[string]string{"password": "pw"}, b).body["error"]; e != "banned_from_session" {
		t.Fatalf("kick+ban: %v", e)
	}
	r.call("POST", path+"/close", nil, a)
	if e := r.call("POST", "/v1/sessions/join-by-code", map[string]string{"code": code}, b).body["error"]; e != "no_session" {
		t.Fatalf("code of a closed session: %v", e)
	}
}

func TestNamesTagsAdmin(t *testing.T) {
	if s := newRig(t).call("GET", "/admin", nil, "").status; s != 403 {
		t.Fatalf("admin page without config: %d", s)
	}
	t.Setenv("ADMIN_ACCOUNTS", " Bossy , other")
	r := newRig(t)
	boss, a, b := r.register("bossy"), r.register("alice"), r.register("bobby")
	if res := r.call("GET", "/admin", nil, ""); res.status != 200 || !strings.Contains(string(res.raw), "OrbiSkate admin") {
		t.Fatalf("admin page: %d", res.status)
	}
	made := r.call("POST", "/v1/sessions", map[string]any{"name": "Room", "capacity": 4}, a)
	id := itoa(int(made.body["session"].(map[string]any)["id"].(float64)))
	r.call("POST", "/v1/sessions/"+id+"/join", map[string]string{}, b)
	list := r.call("GET", "/sessionbrowser.json", nil, "")
	if !strings.Contains(string(list.raw), `"names":"alice,bobby"`) || strings.Contains(string(list.raw), `"code"`) {
		t.Fatalf("list: %s", list.raw)
	}
	if s := r.call("GET", "/v1/admin/accounts", nil, a).status; s != 403 {
		t.Fatalf("non-admin: %d", s)
	}
	if s := r.call("GET", "/v1/admin/accounts", nil, "").status; s != 401 {
		t.Fatalf("anonymous: %d", s)
	}
	found := r.call("GET", "/v1/admin/accounts?q=ALI", nil, boss)
	accs, _ := found.body["accounts"].([]any)
	if found.status != 200 || len(accs) != 1 || accs[0].(map[string]any)["tag"] != "" {
		t.Fatalf("search: %d %s", found.status, found.raw)
	}
	aid := itoa(int(accs[0].(map[string]any)["id"].(float64)))
	if s := r.call("POST", "/v1/admin/accounts/"+aid+"/tag", map[string]string{"tag": "god"}, boss).status; s != 400 {
		t.Fatalf("bad tag: %d", s)
	}
	if s := r.call("POST", "/v1/admin/accounts/"+aid+"/tag", map[string]string{"tag": "creator"}, a).status; s != 403 {
		t.Fatalf("tag by non-admin: %d", s)
	}
	if s := r.call("POST", "/v1/admin/accounts/999/tag", map[string]string{"tag": "creator"}, boss).status; s != 404 {
		t.Fatalf("tag unknown: %d", s)
	}
	if s := r.call("POST", "/v1/admin/accounts/"+aid+"/tag", map[string]string{"tag": "creator"}, boss).status; s != 200 {
		t.Fatalf("tag: %d", s)
	}
	if me := r.call("GET", "/v1/me", nil, a); me.body["tag"] != "creator" {
		t.Fatalf("me: %s", me.raw)
	}
	mem := r.call("GET", "/v1/sessions/"+id, nil, b).body["members"].([]any)
	if mem[0].(map[string]any)["tag"] != "creator" || mem[1].(map[string]any)["tag"] != "" {
		t.Fatalf("members: %v", mem)
	}
	r.call("POST", "/v1/admin/accounts/"+aid+"/tag", map[string]string{"tag": ""}, boss)
	if me := r.call("GET", "/v1/me", nil, a); me.body["tag"] != "" {
		t.Fatalf("tag not removed: %s", me.raw)
	}
	// ban: token dead at once, login refused, session left; unban restores login
	if s := r.call("POST", "/v1/admin/accounts/"+aid+"/ban", map[string]bool{"banned": true}, boss).status; s != 200 {
		t.Fatalf("ban: %d", s)
	}
	if s := r.call("GET", "/v1/me", nil, a).status; s != 401 {
		t.Fatalf("banned token: %d", s)
	}
	if s := r.call("POST", "/v1/login", map[string]string{"name": "alice", "password": "password123"}, "").status; s != 403 {
		t.Fatalf("banned login: %d", s)
	}
	r.call("POST", "/v1/admin/accounts/"+aid+"/ban", map[string]bool{"banned": false}, boss)
	if s := r.call("POST", "/v1/login", map[string]string{"name": "alice", "password": "password123"}, "").status; s != 200 {
		t.Fatalf("unbanned login: %d", s)
	}
}

func TestFriendsAndCreatorStyle(t *testing.T) {
	t.Setenv("ADMIN_ACCOUNTS", "bossy")
	r := newRig(t)
	boss, a, b := r.register("bossy"), r.register("alice"), r.register("bobby")
	id := func(tok string) string { return itoa(int(r.call("GET", "/v1/me", nil, tok).body["id"].(float64))) }
	aid, bid := id(a), id(b)
	status := func(tok, path, method string) (int, any) {
		res := r.call(method, path, nil, tok)
		return res.status, res.body["status"]
	}
	if s, _ := status(a, "/v1/friends/"+aid, "POST"); s != 400 {
		t.Fatalf("self: %d", s)
	}
	if s, _ := status(a, "/v1/friends/999", "POST"); s != 404 {
		t.Fatalf("unknown: %d", s)
	}
	if s, st := status(a, "/v1/friends/"+bid, "POST"); s != 200 || st != "pending" {
		t.Fatalf("request: %d %v", s, st)
	}
	if res := r.call("GET", "/v1/friends", nil, a); !strings.Contains(string(res.raw), `"status":"outgoing"`) {
		t.Fatalf("outgoing: %s", res.raw)
	}
	if res := r.call("GET", "/v1/friends", nil, b); !strings.Contains(string(res.raw), `"status":"incoming"`) || !strings.Contains(string(res.raw), `"name":"alice"`) {
		t.Fatalf("incoming: %s", res.raw)
	}
	if s, st := status(b, "/v1/friends/"+aid, "POST"); s != 200 || st != "friends" {
		t.Fatalf("accept: %d %v", s, st)
	}
	for _, tok := range []string{a, b} {
		if res := r.call("GET", "/v1/friends", nil, tok); !strings.Contains(string(res.raw), `"status":"friends"`) || strings.Count(string(res.raw), `"id"`) != 1 {
			t.Fatalf("friends: %s", res.raw)
		}
	}
	r.call("DELETE", "/v1/friends/"+bid, nil, a)
	if res := r.call("GET", "/v1/friends", nil, b); string(res.raw) != "{\"friends\":[]}" {
		t.Fatalf("removed: %s", res.raw)
	}
	// decline an incoming request
	r.call("POST", "/v1/friends/"+bid, nil, a)
	r.call("DELETE", "/v1/friends/"+aid, nil, b)
	if res := r.call("GET", "/v1/friends", nil, a); strings.Contains(string(res.raw), "bobby") {
		t.Fatalf("declined: %s", res.raw)
	}
	// limit: 100 entries, the 101st is refused
	store := r.store
	for i := 0; i < maxFriends; i++ {
		store.db.Exec(`INSERT INTO accounts (name, salt, hash, created, last_login) VALUES (?, x'00', x'00', 0, 0)`, "fill"+itoa(i))
	}
	store.db.Exec(`INSERT INTO friend_requests (from_acc, to_acc) SELECT (SELECT id FROM accounts WHERE name = 'alice'), id FROM accounts WHERE name LIKE 'fill%'`)
	if res := r.call("POST", "/v1/friends/"+bid, nil, a); res.status != 400 || res.body["error"] != "friends_full" {
		t.Fatalf("limit: %d %s", res.status, res.raw)
	}

	// creator style
	if res := r.call("POST", "/v1/me/tag", map[string]any{"color": "FF8800"}, a); res.status != 403 || res.body["error"] != "not_creator" {
		t.Fatalf("not creator: %d %s", res.status, res.raw)
	}
	r.call("POST", "/v1/admin/accounts/"+aid+"/tag", map[string]string{"tag": "creator"}, boss)
	if res := r.call("POST", "/v1/me/tag", map[string]any{"color": "FF88"}, a); res.status != 400 || res.body["error"] != "bad_color" {
		t.Fatalf("bad color: %d %s", res.status, res.raw)
	}
	if res := r.call("POST", "/v1/me/tag", map[string]any{"color": "ff8800"}, a); res.status != 200 {
		t.Fatalf("set color: %d %s", res.status, res.raw)
	}
	if me := r.call("GET", "/v1/me", nil, a); me.body["tag_color"] != "FF8800" || me.body["tag_hidden"] != false {
		t.Fatalf("me: %s", me.raw)
	}
	made := r.call("POST", "/v1/sessions", map[string]any{"name": "Room", "capacity": 4}, a)
	sid := itoa(int(made.body["session"].(map[string]any)["id"].(float64)))
	mem := func() map[string]any {
		return r.call("GET", "/v1/sessions/"+sid, nil, a).body["members"].([]any)[0].(map[string]any)
	}
	if m := mem(); m["tag"] != "creator" || m["tag_color"] != "FF8800" || m["id"] != float64(mustAtoi(aid)) {
		t.Fatalf("member: %v", m)
	}
	r.call("POST", "/v1/me/tag", map[string]any{"color": "FF8800", "hidden": true}, a)
	if m := mem(); m["tag"] != "" || m["tag_color"] != "" {
		t.Fatalf("hidden member: %v", m)
	}
	if me := r.call("GET", "/v1/me", nil, a); me.body["tag"] != "creator" || me.body["tag_hidden"] != true {
		t.Fatalf("me hidden: %s", me.raw)
	}
	r.call("POST", "/v1/admin/accounts/"+aid+"/tag", map[string]string{"tag": ""}, boss)
	if me := r.call("GET", "/v1/me", nil, a); me.body["tag_color"] != "" || me.body["tag_hidden"] != false {
		t.Fatalf("style not cleared: %s", me.raw)
	}
}

func mustAtoi(s string) int { n, _ := strconv.Atoi(s); return n }

func TestInvites(t *testing.T) {
	r := newRig(t)
	clock := time.Now()
	r.hub.now = func() time.Time { return clock }
	a, b, c := r.register("alice"), r.register("bobby"), r.register("carol")
	id := func(tok string) uint32 { return uint32(r.call("GET", "/v1/me", nil, tok).body["id"].(float64)) }
	aid, bid, cid := id(a), id(b), id(c)
	made := r.call("POST", "/v1/sessions", map[string]any{"name": "Alice's session", "capacity": 4, "password": "pw"}, a)
	sid := itoa(int(made.body["session"].(map[string]any)["id"].(float64)))
	inv := func(tok string, target uint32) resp {
		return r.call("POST", "/v1/sessions/"+sid+"/invite", map[string]uint32{"account_id": target}, tok)
	}
	want := func(res resp, status int, code string) {
		t.Helper()
		if res.status != status || (code != "" && res.body["error"] != code) {
			t.Fatalf("want %d %s, got %d %s", status, code, res.status, res.raw)
		}
	}
	want(inv(b, aid), 403, "not_member")
	want(inv(a, aid), 400, "self")
	want(inv(a, 9999), 404, "no_account")
	want(inv(a, bid), 400, "not_friend")
	r.call("POST", "/v1/friends/"+itoa(int(bid)), nil, a)
	want(inv(a, bid), 400, "not_friend") // only requested, not accepted
	r.call("POST", "/v1/friends/"+itoa(int(aid)), nil, b)
	want(inv(a, bid), 200, "")
	want(inv(a, bid), 200, "") // refresh, still one pending
	got := r.call("GET", "/v1/invites", nil, b)
	if string(got.raw) != `{"invites":[{"id":2,"from":"alice","session_id":`+sid+`,"session":"Alice's session"}]}`+"\n" &&
		string(got.raw) != `{"invites":[{"id":2,"from":"alice","session_id":`+sid+`,"session":"Alice's session"}]}` {
		t.Fatalf("invites: %s", got.raw)
	}
	if got := r.call("GET", "/v1/invites", nil, b); strings.Contains(string(got.raw), "alice") {
		t.Fatalf("delivered twice: %s", got.raw)
	}
	// TTL
	want(inv(a, bid), 200, "")
	clock = clock.Add(inviteTTL + time.Second)
	if got := r.call("GET", "/v1/invites", nil, b); strings.Contains(string(got.raw), "alice") {
		t.Fatalf("expired invite delivered: %s", got.raw)
	}
	// session gone -> dropped
	want(inv(a, bid), 200, "")
	// already in; password never leaks
	if j := r.call("POST", "/v1/sessions/"+sid+"/join", map[string]string{"password": "pw"}, b); j.status != 200 {
		t.Fatalf("join: %s", j.raw)
	}
	want(inv(a, bid), 409, "already_in")
	if raw := r.call("GET", "/v1/invites", nil, b).raw; strings.Contains(string(raw), "pw") {
		t.Fatalf("leak: %s", raw)
	}
	r.call("POST", "/v1/sessions/"+sid+"/leave", nil, b)
	// banned
	r.call("POST", "/v1/sessions/"+sid+"/join", map[string]string{"password": "pw"}, b)
	r.call("POST", "/v1/sessions/"+sid+"/ban", map[string]int{"slot": 1}, a)
	want(inv(a, bid), 403, "banned_from_session")
	// rate limit: 10 per minute, then free again
	r.call("POST", "/v1/friends/"+itoa(int(cid)), nil, a)
	r.call("POST", "/v1/friends/"+itoa(int(aid)), nil, c)
	clock = clock.Add(time.Minute)
	for i := 0; i < 10; i++ {
		want(inv(a, cid), 200, "")
	}
	want(inv(a, cid), 429, "rate_limited")
	clock = clock.Add(time.Minute)
	want(inv(a, cid), 200, "")
	// session closed -> invites dropped
	r.call("POST", "/v1/sessions/"+sid+"/close", nil, a)
	if got := r.call("GET", "/v1/invites", nil, c); string(got.raw) != "{\"invites\":[]}\n" && string(got.raw) != "{\"invites\":[]}" {
		t.Fatalf("closed session invites: %s", got.raw)
	}
}
