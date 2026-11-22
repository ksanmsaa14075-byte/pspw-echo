// SPDX-License-Identifier: GPL-3.0-or-later

package main

import (
	"crypto/sha256"
	"crypto/subtle"
	"encoding/binary"
	"encoding/json"
	"net/http"
	"net/netip"
	"slices"
	"sort"
	"strings"
	"sync"
	"sync/atomic"
	"time"
	"unicode"
)

const (
	ticketTTL  = 60 * time.Second // time to send the first UDP packet after joining
	pendingTTL = 30 * time.Second // a reserved slot nobody said hello on is freed after this
)

type apiError struct {
	Status int
	Code   string
}

func (e *apiError) Error() string { return e.Code }

// Peer is one player's UDP endpoint, created by a valid HELLO. Immutable except for the rate-limit state.
type Peer struct {
	id      uint32
	addr    netip.AddrPort
	slot    uint8
	account uint32
	sess    *Session
	last    atomic.Int64 // unix ms of the last packet
	mu      sync.Mutex
	pk, by  float64 // token buckets: packets, bytes
	t       int64   // unix ms of the last refill
}

// allow spends one packet of n bytes from the peer's buckets (refilled at pps / bps, one second of burst).
func (p *Peer) allow(n int, now int64, pps, bps int) bool {
	p.mu.Lock()
	defer p.mu.Unlock()
	dt := float64(now-p.t) / 1000
	p.t = now
	p.pk = min(p.pk+dt*float64(pps), float64(pps))
	p.by = min(p.by+dt*float64(bps), float64(bps))
	if p.pk < 1 || p.by < float64(n) {
		return false
	}
	p.pk--
	p.by -= float64(n)
	return true
}

type member struct {
	account uint32
	name    string
	at      time.Time
	peer    *Peer // nil until the player's first UDP packet
}

type Session struct {
	id       uint32
	name     string
	mapName  string
	dest     string // the host's current travel destination id (SetMap), "" until the host says
	capacity int
	pass     *passwordHash
	mu       sync.RWMutex // guards members, count, host
	members  []*member    // index = slot
	count    int
	host     int
	kicked   map[uint32]bool   // accounts the host kicked: they cannot join this session again
	banned   map[uint32]string // accounts the host banned (id -> name): same, but listed and reversible by unban
	code     string            // short join code, unique among open sessions
	mods     []ModRef          // the host's enabled mods (SetMods), nil until it says
}

// ModRef is one enabled mod: its catalog id (the mods.json folder name, "Namespace-Name") and version.
type ModRef struct {
	ID      string `json:"id"`
	Version string `json:"version"`
}

type passwordHash struct{ salt, hash []byte }

func hashPass(salt []byte, pw string) []byte {
	h := sha256.Sum256(append(append([]byte{}, salt...), pw...)) // ponytail: a room password is low value; argon2 if it ever guards more
	return h[:]
}

type SessionInfo struct {
	ID       uint32   `json:"id"`
	Name     string   `json:"name"`
	Map      string   `json:"map"`
	Dest     string   `json:"destination"`
	Capacity int      `json:"capacity"`
	Players  int      `json:"players"`
	Locked   bool     `json:"locked"`
	Host     string   `json:"host"`
	HostID   uint32   `json:"host_id"`         // the host's account id (favorites)
	Names    string   `json:"names,omitempty"` // list only: players, host first, comma-joined
	Code     string   `json:"code,omitempty"`  // members only: create / join replies, never the list
	Mods     []ModRef `json:"mods,omitempty"`  // members only, kept last: old clients read the fields above with strstr
}

// Joined is what create and join return; the API adds the relay address.
type Joined struct {
	Session SessionInfo `json:"session"`
	Slot    int         `json:"slot"`
	Ticket  string      `json:"-"`
}

// Hub holds the sessions and the relay's peer table. Lock order: Hub.mu, then Session.mu.
// The relay's hot path takes only Session.mu (read) and the lock-free peers map.
type Hub struct {
	cfg  Config
	key  []byte
	send func(b []byte, to netip.AddrPort)

	mu        sync.RWMutex
	byID      map[uint32]*Session
	byAccount map[uint32]struct {
		sid  uint32
		slot int
	}
	nextID uint32
	byCode map[string]uint32 // join code -> session id
	peers  sync.Map          // peer id (uint32) -> *Peer

	now     func() time.Time // injectable clock (invites)
	invMu   sync.Mutex
	invites map[uint32][]invite    // target account -> pending invites, oldest first
	invSent map[uint32][]time.Time // caller account -> recent invite times (rate limit)
	invNext uint32

	listMu   sync.Mutex
	listAt   time.Time
	listJSON []byte
}

func newHub(cfg Config, key []byte) *Hub {
	return &Hub{cfg: cfg, key: key, now: time.Now, invites: map[uint32][]invite{}, invSent: map[uint32][]time.Time{}, byID: map[uint32]*Session{}, byCode: map[string]uint32{}, byAccount: map[uint32]struct {
		sid  uint32
		slot int
	}{}}
}

func printable(s string, min, max int) bool {
	if len(s) < min || len(s) > max {
		return false
	}
	for _, r := range s {
		if unicode.IsControl(r) {
			return false
		}
	}
	return true
}

func (s *Session) info() SessionInfo { // s.mu held
	return SessionInfo{s.id, s.name, s.mapName, s.dest, s.capacity, s.count, s.pass != nil, s.members[s.host].name, s.members[s.host].account, "", s.code, s.mods}
}

// names is the players' names, host first, comma-joined, cut at a name boundary under 250 bytes. s.mu held.
func (s *Session) names() string {
	out := s.members[s.host].name
	for i, m := range s.members {
		if m != nil && i != s.host {
			if len(out)+1+len(m.name) > 250 {
				break
			}
			out += "," + m.name
		}
	}
	return out
}

// joined reserves nothing: the caller has already put the member in its slot.
func (h *Hub) joined(s *Session, slot int) *Joined {
	s.mu.RLock()
	info := s.info()
	acc := s.members[slot].account
	s.mu.RUnlock()
	t := makeTicket(h.key, ticket{acc, s.id, uint8(slot), uint32(time.Now().Add(ticketTTL).Unix())})
	return &Joined{Session: info, Slot: slot, Ticket: base64RawURL(t)}
}

// take puts a new member in the lowest free slot. Hub.mu and s.mu held.
func (h *Hub) take(s *Session, acc Account) int {
	slot := 0
	for s.members[slot] != nil {
		slot++
	}
	s.members[slot] = &member{account: acc.ID, name: acc.Name, at: time.Now()}
	s.count++
	h.byAccount[acc.ID] = struct {
		sid  uint32
		slot int
	}{s.id, slot}
	return slot
}

func (h *Hub) Create(acc Account, name string, capacity int, mapName, password string) (*Joined, error) {
	if !printable(name, 1, 48) || capacity < 2 || capacity > h.cfg.MaxPlayers ||
		!printable(mapName, 0, 128) || !printable(password, 0, 64) {
		return nil, &apiError{http.StatusBadRequest, "bad_session"}
	}
	// The name is public in the session browser, which needs no account: same filter as registration
	// (moderation.go). Checked at creation only, so a list update never closes a running session.
	if badName(name) {
		return nil, &apiError{http.StatusBadRequest, "name_not_allowed"}
	}
	h.mu.Lock()
	defer h.mu.Unlock()
	if len(h.byID) >= h.cfg.MaxSessions {
		return nil, &apiError{http.StatusServiceUnavailable, "server_full"}
	}
	h.leaveLocked(acc.ID)
	h.nextID++
	s := &Session{id: h.nextID, name: name, mapName: mapName, capacity: capacity, members: make([]*member, capacity)}
	if password != "" {
		salt := randBytes(8)
		s.pass = &passwordHash{salt, hashPass(salt, password)}
	}
	for { // 32^6 codes: a collision is rare, retry
		s.code = newJoinCode()
		if _, dup := h.byCode[s.code]; !dup {
			break
		}
	}
	h.byCode[s.code] = s.id
	h.byID[s.id] = s
	s.mu.Lock()
	slot := h.take(s, acc)
	s.mu.Unlock()
	return h.joined(s, slot), nil
}

func (h *Hub) Join(acc Account, id uint32, password string) (*Joined, error) {
	h.mu.Lock()
	defer h.mu.Unlock()
	s := h.byID[id]
	if s == nil {
		return nil, &apiError{http.StatusNotFound, "no_session"}
	}
	if at, ok := h.byAccount[acc.ID]; ok && at.sid == id {
		return h.joined(s, at.slot), nil // reconnect: same slot, fresh ticket
	}
	if _, ok := s.banned[acc.ID]; ok {
		return nil, &apiError{http.StatusForbidden, "banned_from_session"}
	}
	if s.kicked[acc.ID] {
		return nil, &apiError{http.StatusForbidden, "kicked"}
	}
	if s.pass != nil && subtle.ConstantTimeCompare(hashPass(s.pass.salt, password), s.pass.hash) != 1 {
		return nil, &apiError{http.StatusForbidden, "wrong_password"}
	}
	s.mu.RLock()
	full := s.count >= s.capacity
	s.mu.RUnlock()
	if full {
		return nil, &apiError{http.StatusConflict, "session_full"}
	}
	h.leaveLocked(acc.ID)
	s.mu.Lock()
	slot := h.take(s, acc)
	s.mu.Unlock()
	return h.joined(s, slot), nil
}

// newJoinCode is 6 symbols of the pairing alphabet (no 0/O/1/I).
func newJoinCode() string {
	b := randBytes(6)
	for i := range b {
		b[i] = codeAlphabet[int(b[i])&31]
	}
	return string(b)
}

// drop forgets a session. Hub.mu held.
func (h *Hub) drop(s *Session) {
	delete(h.byID, s.id)
	delete(h.byCode, s.code)
}

// JoinByCode is Join for the session with this code (case-insensitive).
func (h *Hub) JoinByCode(acc Account, code, password string) (*Joined, error) {
	h.mu.RLock()
	id, ok := h.byCode[strings.ToUpper(strings.TrimSpace(code))]
	h.mu.RUnlock()
	if !ok {
		return nil, &apiError{http.StatusNotFound, "no_session"}
	}
	return h.Join(acc, id, password)
}

// HostedBy is the open session whose current host is this account, 0 if none.
func (h *Hub) HostedBy(account uint32) uint32 {
	h.mu.RLock()
	defer h.mu.RUnlock()
	for _, s := range h.byID {
		s.mu.RLock()
		m := s.members[s.host]
		s.mu.RUnlock()
		if m != nil && m.account == account {
			return s.id
		}
	}
	return 0
}

func (h *Hub) Leave(account uint32) {
	h.mu.Lock()
	h.leaveLocked(account)
	h.mu.Unlock()
}

func (h *Hub) leaveLocked(account uint32) {
	if at, ok := h.byAccount[account]; ok {
		h.removeLocked(h.byID[at.sid], at.slot)
	}
}

// removeLocked frees a slot, tells the others, hands over the host role and closes an empty session. Hub.mu held.
func (h *Hub) removeLocked(s *Session, slot int) {
	s.mu.Lock()
	m := s.members[slot]
	if m == nil {
		s.mu.Unlock()
		return
	}
	s.members[slot] = nil
	s.count--
	if m.peer != nil {
		h.peers.Delete(m.peer.id)
		h.announce(s, slot, 2, nil)
	}
	if s.count > 0 && s.host == slot {
		for i, o := range s.members { // the lowest slot takes over
			if o != nil {
				s.host = i
				break
			}
		}
	}
	empty := s.count == 0
	s.mu.Unlock()
	delete(h.byAccount, m.account)
	if empty {
		h.drop(s)
	}
}

type MemberInfo struct {
	Slot      int    `json:"slot"`
	Name      string `json:"name"`
	Host      bool   `json:"host"`
	Connected bool   `json:"connected"` // said hello on the relay
	ID        uint32 `json:"id"`        // account id
	Tag       string `json:"tag"`       // account tag: "" or "creator"; "" when the creator hides it
	TagColor  string `json:"tag_color"`
}

// Members lists the players of a session the caller is in.
func (h *Hub) Members(acc Account, id uint32) (SessionInfo, []MemberInfo, error) {
	h.mu.RLock()
	defer h.mu.RUnlock()
	s := h.byID[id]
	if s == nil {
		return SessionInfo{}, nil, &apiError{http.StatusNotFound, "no_session"}
	}
	if at, ok := h.byAccount[acc.ID]; !ok || at.sid != id {
		return SessionInfo{}, nil, &apiError{http.StatusForbidden, "not_member"}
	}
	s.mu.RLock()
	defer s.mu.RUnlock()
	rows := make([]MemberInfo, 0, s.count)
	for slot, m := range s.members {
		if m != nil {
			rows = append(rows, MemberInfo{Slot: slot, Name: m.name, Host: slot == s.host, Connected: m.peer != nil, ID: m.account})
		}
	}
	return s.info(), rows, nil
}

// hostOf is the session the caller hosts. Hub.mu held.
func (h *Hub) hostOf(acc Account, id uint32) (*Session, error) {
	s := h.byID[id]
	if s == nil {
		return nil, &apiError{http.StatusNotFound, "no_session"}
	}
	s.mu.RLock()
	host := s.members[s.host] != nil && s.members[s.host].account == acc.ID
	s.mu.RUnlock()
	if !host {
		return nil, &apiError{http.StatusForbidden, "not_host"}
	}
	return s, nil
}

// tell sends an EVENT (3 kicked, 4 closed) to one member, so its client leaves at once instead of timing out. s.mu held.
func (h *Hub) tell(s *Session, slot int, what byte) {
	if m := s.members[slot]; m != nil && m.peer != nil {
		h.send([]byte{magic, typeEvent, byte(slot), 0, 0, 0, 0, 0, what, byte(slot)}, m.peer.addr)
	}
}

// Kick removes a player from the caller's session for good (this session only). ban also lists them for unban.
func (h *Hub) Kick(acc Account, id uint32, slot int, ban bool) error {
	h.mu.Lock()
	defer h.mu.Unlock()
	s, err := h.hostOf(acc, id)
	if err != nil {
		return err
	}
	s.mu.Lock()
	if slot < 0 || slot >= len(s.members) || s.members[slot] == nil || slot == s.host {
		s.mu.Unlock()
		return &apiError{http.StatusBadRequest, "bad_slot"}
	}
	if s.kicked == nil {
		s.kicked = map[uint32]bool{}
	}
	s.kicked[s.members[slot].account] = true
	if ban {
		if s.banned == nil {
			s.banned = map[uint32]string{}
		}
		s.banned[s.members[slot].account] = s.members[slot].name
	}
	h.tell(s, slot, evKicked)
	s.mu.Unlock()
	h.removeLocked(s, slot)
	return nil
}

type BanInfo struct {
	AccountID uint32 `json:"account_id"`
	Name      string `json:"name"`
}

// Bans lists the accounts the caller banned from their session.
func (h *Hub) Bans(acc Account, id uint32) ([]BanInfo, error) {
	h.mu.RLock()
	defer h.mu.RUnlock()
	s := h.byID[id]
	if s == nil {
		return nil, &apiError{http.StatusNotFound, "no_session"}
	}
	s.mu.RLock()
	defer s.mu.RUnlock()
	if m := s.members[s.host]; m == nil || m.account != acc.ID {
		return nil, &apiError{http.StatusForbidden, "not_host"}
	}
	rows := make([]BanInfo, 0, len(s.banned))
	for a, n := range s.banned {
		rows = append(rows, BanInfo{a, n})
	}
	sort.Slice(rows, func(i, j int) bool { return rows[i].AccountID < rows[j].AccountID })
	return rows, nil
}

// Unban lets a banned account (and a kicked one) join the caller's session again.
func (h *Hub) Unban(acc Account, id, account uint32) error {
	h.mu.Lock()
	defer h.mu.Unlock()
	s, err := h.hostOf(acc, id)
	if err != nil {
		return err
	}
	s.mu.Lock()
	defer s.mu.Unlock()
	if _, ok := s.banned[account]; !ok {
		return &apiError{http.StatusNotFound, "not_banned"}
	}
	delete(s.banned, account)
	delete(s.kicked, account)
	return nil
}

// Close ends the caller's session for everyone.
func (h *Hub) Close(acc Account, id uint32) error {
	h.mu.Lock()
	defer h.mu.Unlock()
	s, err := h.hostOf(acc, id)
	if err != nil {
		return err
	}
	s.mu.Lock()
	for slot, m := range s.members {
		if m != nil {
			h.tell(s, slot, evClosed)
			if m.peer != nil {
				h.peers.Delete(m.peer.id)
			}
			delete(h.byAccount, m.account)
			s.members[slot] = nil
		}
	}
	s.count = 0
	s.mu.Unlock()
	h.drop(s)
	return nil
}

// SetMap records the map the host is on now (dest: a travel destination id, name: shown in the browser) and tells the
// guests (EVENT 5), who read it back with GET /v1/sessions/{id} and travel there.
func (h *Hub) SetMap(acc Account, id uint32, dest, name string) error {
	if !printable(dest, 1, 64) || !printable(name, 0, 128) {
		return &apiError{http.StatusBadRequest, "bad_map"}
	}
	h.mu.Lock()
	defer h.mu.Unlock()
	s, err := h.hostOf(acc, id)
	if err != nil {
		return err
	}
	s.mu.Lock()
	defer s.mu.Unlock()
	if s.dest == dest && (name == "" || s.mapName == name) {
		return nil
	}
	s.dest = dest
	if name != "" {
		s.mapName = name
	}
	h.announce(s, s.host, evMap, s.members[s.host].peer)
	return nil
}

const (
	maxMods       = 32
	maxModsLength = 2048 // the JSON of the list: the plugin keeps it in a fixed buffer
)

// modToken is a catalog id or version: Thunderstore characters only, so the plugin's flat JSON reading stays safe.
func modToken(s string, min, max int) bool {
	if len(s) < min || len(s) > max {
		return false
	}
	for _, r := range s {
		if !(r >= 'a' && r <= 'z' || r >= 'A' && r <= 'Z' || r >= '0' && r <= '9' || strings.ContainsRune("_.+-", r)) {
			return false
		}
	}
	return true
}

// SetMods records the host's enabled mods and tells the guests (EVENT 6), who read them back with GET /v1/sessions/{id}
// and install the ones they lack.
func (h *Hub) SetMods(acc Account, id uint32, mods []ModRef) error {
	if len(mods) > maxMods {
		return &apiError{http.StatusBadRequest, "too_many_mods"}
	}
	for _, m := range mods {
		if !modToken(m.ID, 1, 96) || !modToken(m.Version, 0, 24) {
			return &apiError{http.StatusBadRequest, "bad_mod"}
		}
	}
	if b, _ := json.Marshal(mods); len(b) > maxModsLength {
		return &apiError{http.StatusBadRequest, "too_many_mods"}
	}
	h.mu.Lock()
	defer h.mu.Unlock()
	s, err := h.hostOf(acc, id)
	if err != nil {
		return err
	}
	s.mu.Lock()
	defer s.mu.Unlock()
	if slices.Equal(s.mods, mods) {
		return nil
	}
	s.mods = mods
	h.announce(s, s.host, evMods, s.members[s.host].peer)
	return nil
}

// announce sends an EVENT (1 joined, 2 left) about slot to everyone else in s. s.mu held.
func (h *Hub) announce(s *Session, slot int, what byte, except *Peer) {
	ev := [10]byte{magic, typeEvent, byte(slot), 0, 0, 0, 0, 0, what, byte(slot)}
	for _, q := range s.members {
		if q != nil && q.peer != nil && q.peer != except {
			h.send(ev[:], q.peer.addr)
		}
	}
}

// hello turns a valid ticket plus the packet's source address into a peer.
func (h *Hub) hello(payload []byte, from netip.AddrPort, now time.Time) {
	t, ok := readTicket(h.key, payload)
	if !ok || int64(t.exp) < now.Unix() {
		return
	}
	h.mu.RLock()
	s := h.byID[t.session]
	h.mu.RUnlock()
	if s == nil {
		return
	}
	s.mu.Lock()
	defer s.mu.Unlock()
	if int(t.slot) >= len(s.members) || s.members[t.slot] == nil || s.members[t.slot].account != t.account {
		return
	}
	m := s.members[t.slot]
	old := m.peer
	if old != nil {
		h.peers.Delete(old.id) // same player again (reconnect, new NAT port): the new address replaces the old
	}
	p := &Peer{addr: from, slot: t.slot, account: t.account, sess: s, pk: float64(h.cfg.PeerPPS), by: float64(h.cfg.PeerBPS), t: now.UnixMilli()}
	p.last.Store(now.UnixMilli())
	for {
		p.id = binary.LittleEndian.Uint32(randBytes(4))
		if _, dup := h.peers.LoadOrStore(p.id, p); p.id != 0 && !dup {
			break
		}
	}
	m.peer = p
	ack := [8]byte{magic, typeAck, t.slot, byte(s.capacity)}
	binary.LittleEndian.PutUint32(ack[4:], p.id)
	h.send(ack[:], from)
	if old == nil {
		h.announce(s, int(t.slot), 1, p)
		for i, q := range s.members { // tell the newcomer who is already there
			if q != nil && q.peer != nil && q != m {
				h.send([]byte{magic, typeEvent, byte(i), 0, 0, 0, 0, 0, 1, byte(i)}, from)
			}
		}
	}
}

// Bye removes a peer that said goodbye.
func (h *Hub) Bye(p *Peer) {
	h.mu.Lock()
	defer h.mu.Unlock()
	p.sess.mu.RLock()
	m := p.sess.members[p.slot]
	p.sess.mu.RUnlock()
	if m != nil && m.peer == p {
		h.removeLocked(p.sess, int(p.slot))
	}
}

// Sweep drops peers that went silent and slots that were reserved but never used.
func (h *Hub) Sweep() {
	now := time.Now()
	idle := now.Add(-h.cfg.PeerIdle).UnixMilli()
	pending := now.Add(-pendingTTL)
	h.mu.Lock()
	defer h.mu.Unlock()
	for _, s := range h.byID {
		var stale []int
		s.mu.RLock()
		for slot, m := range s.members {
			if m != nil && ((m.peer != nil && m.peer.last.Load() < idle) || (m.peer == nil && m.at.Before(pending))) {
				stale = append(stale, slot)
			}
		}
		s.mu.RUnlock()
		for _, slot := range stale { // removeLocked deletes map keys only: safe while ranging
			h.removeLocked(s, slot)
		}
	}
}

// List is the JSON of all sessions, rebuilt at most once a second however many clients poll.
func (h *Hub) List() []byte {
	h.listMu.Lock()
	defer h.listMu.Unlock()
	if h.listJSON == nil || time.Since(h.listAt) > time.Second {
		h.mu.RLock()
		rows := make([]SessionInfo, 0, len(h.byID))
		for _, s := range h.byID {
			s.mu.RLock()
			row := s.info()
			row.Names = s.names()
			row.Code = ""  // the list is public (/sessionbrowser.json) and shown to every account
			row.Mods = nil // the plugin splits list rows at '}': no nested objects there
			rows = append(rows, row)
			s.mu.RUnlock()
		}
		h.mu.RUnlock()
		h.listJSON, _ = json.Marshal(rows)
		h.listAt = time.Now()
	}
	return h.listJSON
}

func (h *Hub) Counts() (sessions, players int) {
	h.mu.RLock()
	defer h.mu.RUnlock()
	return len(h.byID), len(h.byAccount)
}

func base64RawURL(b []byte) string { return b64.EncodeToString(b) }

const (
	inviteTTL         = 5 * time.Minute
	invitesPerMin     = 10
	maxPendingInvites = 10
)

type invite struct {
	id, from, sid uint32
	fromName      string
	at            time.Time
}

type InviteInfo struct {
	ID      uint32 `json:"id"`
	From    string `json:"from"`
	Session uint32 `json:"session_id"`
	Name    string `json:"session"`
}

// Invite queues an invite from a session member to target. check validates the target (self / no_account / not_friend);
// it runs after the membership test so non-members learn nothing. In memory only, lost on restart.
func (h *Hub) Invite(acc Account, id, target uint32, check func() error) error {
	h.mu.RLock()
	defer h.mu.RUnlock()
	s := h.byID[id]
	if s == nil {
		return &apiError{http.StatusNotFound, "no_session"}
	}
	if at, ok := h.byAccount[acc.ID]; !ok || at.sid != id {
		return &apiError{http.StatusForbidden, "not_member"}
	}
	if err := check(); err != nil {
		return err
	}
	s.mu.RLock()
	in := false
	for _, m := range s.members {
		in = in || m != nil && m.account == target
	}
	_, banned := s.banned[target]
	banned = banned || s.kicked[target]
	s.mu.RUnlock()
	if banned {
		return &apiError{http.StatusForbidden, "banned_from_session"}
	}
	if in {
		return &apiError{http.StatusConflict, "already_in"}
	}
	now := h.now()
	h.invMu.Lock()
	defer h.invMu.Unlock()
	sent := h.invSent[acc.ID][:0]
	for _, t := range h.invSent[acc.ID] {
		if now.Sub(t) < time.Minute {
			sent = append(sent, t)
		}
	}
	if len(sent) >= invitesPerMin {
		h.invSent[acc.ID] = sent
		return &apiError{http.StatusTooManyRequests, "rate_limited"}
	}
	h.invSent[acc.ID] = append(sent, now)
	h.invNext++
	list := h.invites[target][:0:0]
	for _, v := range h.invites[target] {
		if now.Sub(v.at) < inviteTTL && !(v.from == acc.ID && v.sid == id) {
			list = append(list, v)
		}
	}
	list = append(list, invite{h.invNext, acc.ID, id, acc.Name, now})
	if len(list) > maxPendingInvites {
		list = list[len(list)-maxPendingInvites:]
	}
	h.invites[target] = list
	return nil
}

// TakeInvites returns and removes the caller's live invites (not expired, session still open).
func (h *Hub) TakeInvites(account uint32) []InviteInfo {
	h.mu.RLock()
	defer h.mu.RUnlock()
	h.invMu.Lock()
	defer h.invMu.Unlock()
	now := h.now()
	out := []InviteInfo{}
	for _, v := range h.invites[account] {
		if s := h.byID[v.sid]; s != nil && now.Sub(v.at) < inviteTTL {
			out = append(out, InviteInfo{v.id, v.fromName, v.sid, s.name})
		}
	}
	delete(h.invites, account)
	return out
}
