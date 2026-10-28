// SPDX-License-Identifier: GPL-3.0-or-later

package main

import (
	"crypto/rand"
	"crypto/sha256"
	"crypto/subtle"
	"encoding/base64"
	"errors"
	"regexp"
	"runtime"
	"sync"
	"time"

	"golang.org/x/crypto/argon2"
)

type Account struct {
	ID   uint32 `json:"id"`
	Name string `json:"name"`
	Tag  string `json:"tag"` // "" or "creator"
	// Creator tag style; only filled by login and /v1/me (the token cache does not carry it).
	TagColor  string `json:"tag_color"`
	TagHidden bool   `json:"tag_hidden"`
}

var (
	errBusy     = errors.New("busy")
	errBadCreds = errors.New("wrong credentials")
	errBanned   = errors.New("banned")
	nameRe      = regexp.MustCompile(`^[A-Za-z0-9][A-Za-z0-9_-]{1,18}[A-Za-z0-9]$`)
)

func validName(n string) bool     { return nameRe.MatchString(n) }
func validPassword(p string) bool { return len(p) >= 8 && len(p) <= 128 }

type cached struct {
	acc   Account
	until time.Time
}

// Auth: argon2id passwords, bearer tokens of 256 random bits stored as their SHA-256.
type Auth struct {
	store     *Store
	ttl       time.Duration
	sem       chan struct{} // bounds concurrent argon2 runs (64 MiB each)
	dummySalt []byte        // equalises the timing of unknown-name logins
	mu        sync.Mutex
	cache     map[[32]byte]cached // skips the DB on every request
}

func newAuth(store *Store, ttlDays int) *Auth {
	a := &Auth{
		store: store, ttl: time.Duration(ttlDays) * 24 * time.Hour,
		sem: make(chan struct{}, max(2, runtime.NumCPU())), dummySalt: randBytes(16),
		cache: map[[32]byte]cached{},
	}
	return a
}

func randBytes(n int) []byte {
	b := make([]byte, n)
	if _, err := rand.Read(b); err != nil {
		panic(err)
	}
	return b
}

func (a *Auth) derive(pw string, salt []byte) ([]byte, error) {
	select {
	case a.sem <- struct{}{}:
		defer func() { <-a.sem }()
		return argon2.IDKey([]byte(pw), salt, 1, 64*1024, 2, 32), nil
	default:
		return nil, errBusy
	}
}

func (a *Auth) issue(acc Account) (string, error) { return a.issueFor(acc, a.ttl) }

func (a *Auth) issueFor(acc Account, ttl time.Duration) (string, error) {
	tok := randBytes(32)
	h := sha256.Sum256(tok)
	if err := a.store.insertToken(h[:], acc.ID, time.Now().Add(ttl)); err != nil {
		return "", err
	}
	return base64.RawURLEncoding.EncodeToString(tok), nil
}

// Register returns errNameTaken when the name exists (case-insensitive).
func (a *Auth) Register(name, pw string) (string, Account, error) {
	salt := randBytes(16)
	hash, err := a.derive(pw, salt)
	if err != nil {
		return "", Account{}, err
	}
	id, err := a.store.createAccount(name, salt, hash)
	if err != nil {
		return "", Account{}, err
	}
	acc := Account{ID: id, Name: name}
	tok, err := a.issue(acc)
	return tok, acc, err
}

func (a *Auth) Login(name, pw string) (string, Account, error) {
	row, err := a.store.accountByName(name)
	if err != nil {
		return "", Account{}, err
	}
	salt := a.dummySalt
	if row != nil {
		salt = row.Salt
	}
	hash, err := a.derive(pw, salt)
	if err != nil {
		return "", Account{}, err
	}
	if row == nil || subtle.ConstantTimeCompare(hash, row.Hash) != 1 {
		return "", Account{}, errBadCreds
	}
	if row.Banned {
		return "", Account{}, errBanned
	}
	a.store.touchLogin(row.ID)
	acc := Account{ID: row.ID, Name: row.Name, Tag: row.Tag, TagColor: row.Color, TagHidden: row.Hidden}
	tok, err := a.issue(acc)
	return tok, acc, err
}

func tokenHash(token string) ([32]byte, bool) {
	raw, err := base64.RawURLEncoding.DecodeString(token)
	if err != nil || len(raw) != 32 {
		return [32]byte{}, false
	}
	return sha256.Sum256(raw), true
}

func (a *Auth) Authenticate(token string) (Account, bool) {
	h, ok := tokenHash(token)
	if !ok {
		return Account{}, false
	}
	now := time.Now()
	a.mu.Lock()
	c, hit := a.cache[h]
	a.mu.Unlock()
	if hit && c.until.After(now) {
		return c.acc, true
	}
	acc, err := a.store.tokenOwner(h[:])
	a.mu.Lock()
	defer a.mu.Unlock()
	if err != nil || acc == nil {
		delete(a.cache, h)
		return Account{}, false
	}
	if len(a.cache) > 100_000 {
		clear(a.cache) // ponytail: wholesale reset; a real LRU if the hit rate ever matters
	}
	a.cache[h] = cached{*acc, now.Add(time.Minute)}
	return *acc, true
}

// dropCache forgets every cached token, so a ban takes effect at once.
func (a *Auth) dropCache() {
	a.mu.Lock()
	clear(a.cache)
	a.mu.Unlock()
}

func (a *Auth) Logout(token string) {
	if h, ok := tokenHash(token); ok {
		a.mu.Lock()
		delete(a.cache, h)
		a.mu.Unlock()
		a.store.deleteToken(h[:])
	}
}
