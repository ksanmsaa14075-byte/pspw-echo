// SPDX-License-Identifier: GPL-3.0-or-later

package main

import (
	"crypto/sha256"
	"encoding/base64"
	"net/http"
	"strconv"
	"strings"
	"sync"
	"time"
)

// Console pairing (device flow): the console asks for a short code, the player types it on the web page while logged in,
// the console polls with its secret and gets a bearer token once. Everything lives in memory: a restart just means
// asking for a new code.
const (
	codeAlphabet = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789" // 32 symbols, no 0/O/1/I
	codeLen      = 6
	codeTTL      = 10 * time.Minute
	pollEvery    = 3
	maxPending   = 10000
	deviceTokTTL = 365 * 24 * time.Hour
)

type pairing struct {
	code    string
	secret  [32]byte // SHA-256 of device_secret
	expires time.Time
	acc     *Account // set on approval
}

type Devices struct {
	mu       sync.Mutex
	byCode   map[string]*pairing
	bySecret map[[32]byte]*pairing
}

func newDevices() *Devices {
	return &Devices{byCode: map[string]*pairing{}, bySecret: map[[32]byte]*pairing{}}
}

// sweep drops expired entries; caller holds mu.
func (d *Devices) sweep(now time.Time) {
	for c, p := range d.byCode {
		if now.After(p.expires) {
			delete(d.byCode, c)
			delete(d.bySecret, p.secret)
		}
	}
}

func (d *Devices) Create() (code, secret string, err error) {
	now := time.Now()
	d.mu.Lock()
	defer d.mu.Unlock()
	d.sweep(now) // ponytail: O(pending) per request; the cap and the IP limit bound it
	if len(d.byCode) >= maxPending {
		return "", "", errBusy
	}
	raw := randBytes(32)
	p := &pairing{secret: sha256.Sum256(raw), expires: now.Add(codeTTL)}
	for {
		b := randBytes(codeLen)
		for i := range b {
			b[i] = codeAlphabet[int(b[i])&31] // 256 is a multiple of 32: no bias
		}
		if p.code = string(b); d.byCode[p.code] == nil {
			break
		}
	}
	d.byCode[p.code] = p
	d.bySecret[p.secret] = p
	return p.code, base64.RawURLEncoding.EncodeToString(raw), nil
}

// Approve binds a pending code to an account. False when unknown, expired or already approved.
func (d *Devices) Approve(code string, acc Account) bool {
	code = strings.ToUpper(strings.NewReplacer(" ", "", "-", "").Replace(code))
	d.mu.Lock()
	defer d.mu.Unlock()
	p := d.byCode[code]
	if p == nil || time.Now().After(p.expires) || p.acc != nil {
		return false
	}
	p.acc = &acc
	return true
}

// Poll: pending, or the approving account (entry consumed), or expired/unknown.
func (d *Devices) Poll(secret string) (state string, acc Account) {
	raw, err := base64.RawURLEncoding.DecodeString(secret)
	if err != nil || len(raw) != 32 {
		return "expired", acc
	}
	h := sha256.Sum256(raw)
	d.mu.Lock()
	defer d.mu.Unlock()
	p := d.bySecret[h]
	if p == nil || time.Now().After(p.expires) {
		return "expired", acc
	}
	if p.acc == nil {
		return "pending", acc
	}
	delete(d.byCode, p.code)
	delete(d.bySecret, h)
	return "approved", *p.acc
}

func (a *API) deviceRoutes(mux *http.ServeMux) {
	mux.HandleFunc("POST /v1/device/code", a.wrap(false, true, func(w http.ResponseWriter, r *http.Request, _ Account, _ string) error {
		code, secret, err := a.devices.Create()
		if err != nil {
			return err
		}
		reply(w, 200, map[string]any{"code": code, "device_secret": secret, "expires_in": int(codeTTL.Seconds()), "interval": pollEvery})
		return nil
	}))
	mux.HandleFunc("POST /v1/device/poll", a.wrap(false, false, func(w http.ResponseWriter, r *http.Request, _ Account, _ string) error {
		var b struct {
			DeviceSecret string `json:"device_secret"`
		}
		if err := readBody(w, r, &b); err != nil {
			return err
		}
		switch state, acc := a.devices.Poll(b.DeviceSecret); state {
		case "pending":
			reply(w, http.StatusAccepted, map[string]string{"status": "pending"})
		case "approved":
			tok, err := a.auth.issueFor(acc, deviceTokTTL)
			if err != nil {
				return err
			}
			reply(w, 200, map[string]any{"token": tok, "account": acc})
		default:
			return &apiError{http.StatusGone, "expired"}
		}
		return nil
	}))
	mux.HandleFunc("POST /v1/device/approve", a.wrap(true, false, func(w http.ResponseWriter, r *http.Request, acc Account, _ string) error {
		// Per account and per IP: 6 symbols of 32 are only safe because guesses are scarce.
		if err := a.approveLim.hit("a" + strconv.FormatUint(uint64(acc.ID), 10)); err != nil {
			return err
		}
		if err := a.approveLim.hit("i" + a.clientIP(r)); err != nil {
			return err
		}
		var b struct{ Code string }
		if err := readBody(w, r, &b); err != nil {
			return err
		}
		if !a.devices.Approve(b.Code, acc) {
			return &apiError{http.StatusNotFound, "no_such_code"}
		}
		reply(w, 200, map[string]bool{"ok": true})
		return nil
	}))
}
