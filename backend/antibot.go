// SPDX-License-Identifier: GPL-3.0-or-later

package main

import (
	"crypto/hmac"
	"crypto/sha256"
	"encoding/base64"
	"encoding/binary"
	"encoding/json"
	"math/bits"
	"net/http"
	"net/url"
	"strings"
	"sync"
	"time"
)

// Proof of work on registration: a script cannot mass-create accounts for free.
// Stateless challenge = ts|nonce signed with a per-process key; replays are refused for its lifetime.
// Solution: counter such that sha256(challenge ":" counter) starts with `bits` zero bits.
type powGate struct {
	key  []byte
	bits int
	mu   sync.Mutex
	used map[string]time.Time
}

const powTTL = 10 * time.Minute

func newPow(bits int) *powGate {
	return &powGate{key: randBytes(32), bits: bits, used: map[string]time.Time{}}
}

func (p *powGate) sign(msg []byte) []byte {
	m := hmac.New(sha256.New, p.key)
	m.Write(msg)
	return m.Sum(nil)
}

func (p *powGate) challenge() string {
	msg := make([]byte, 8, 24)
	binary.BigEndian.PutUint64(msg, uint64(time.Now().Unix()))
	msg = append(msg, randBytes(16)...)
	return base64.RawURLEncoding.EncodeToString(msg) + "." + base64.RawURLEncoding.EncodeToString(p.sign(msg))
}

func (p *powGate) verify(ch, counter string) bool {
	body, sig, ok := strings.Cut(ch, ".")
	msg, err1 := base64.RawURLEncoding.DecodeString(body)
	mac, err2 := base64.RawURLEncoding.DecodeString(sig)
	if !ok || err1 != nil || err2 != nil || len(msg) != 24 || !hmac.Equal(mac, p.sign(msg)) {
		return false
	}
	age := time.Since(time.Unix(int64(binary.BigEndian.Uint64(msg)), 0))
	if age < 0 || age > powTTL || len(counter) > 20 {
		return false
	}
	h := sha256.Sum256([]byte(ch + ":" + counter))
	zeros := 0
	for _, b := range h {
		if b != 0 {
			zeros += bits.LeadingZeros8(b)
			break
		}
		zeros += 8
	}
	if zeros < p.bits {
		return false
	}
	p.mu.Lock()
	defer p.mu.Unlock()
	if _, dup := p.used[ch]; dup {
		return false
	}
	if len(p.used) > 1000 {
		for k, t := range p.used {
			if time.Since(t) > powTTL {
				delete(p.used, k)
			}
		}
	}
	p.used[ch] = time.Now()
	return true
}

// Optional VPN/proxy/hosting check against proxycheck.io. Off unless PROXYCHECK_KEY is set, because it
// sends registering IPs to that service. Fails open: an outage must not block sign-ups.
type proxyCheck struct {
	key   string
	mu    sync.Mutex
	cache map[string]proxyVerdict
}

type proxyVerdict struct {
	bad   bool
	until time.Time
}

func (c *proxyCheck) isProxy(ip string) bool {
	if c.key == "" || ip == "" {
		return false
	}
	c.mu.Lock()
	v, hit := c.cache[ip]
	c.mu.Unlock()
	if hit && time.Now().Before(v.until) {
		return v.bad
	}
	cl := http.Client{Timeout: 3 * time.Second}
	resp, err := cl.Get("https://proxycheck.io/v2/" + url.PathEscape(ip) + "?vpn=1&key=" + url.QueryEscape(c.key))
	if err != nil {
		return false
	}
	defer resp.Body.Close()
	var out map[string]json.RawMessage
	if json.NewDecoder(http.MaxBytesReader(nil, resp.Body, 1<<16)).Decode(&out) != nil {
		return false
	}
	var info struct {
		Proxy string `json:"proxy"`
	}
	json.Unmarshal(out[ip], &info)
	bad := info.Proxy == "yes"
	c.mu.Lock()
	if len(c.cache) > 10_000 {
		clear(c.cache)
	}
	c.cache[ip] = proxyVerdict{bad, time.Now().Add(6 * time.Hour)}
	c.mu.Unlock()
	return bad
}

func powInfo(p *powGate) map[string]any {
	return map[string]any{"challenge": p.challenge(), "bits": p.bits, "expires_in": int(powTTL.Seconds())}
}
