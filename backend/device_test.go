// SPDX-License-Identifier: GPL-3.0-or-later

package main

import (
	"io"
	"net/http"
	"net/http/httptest"
	"regexp"
	"strings"
	"testing"
	"time"
)

func TestDevicePairing(t *testing.T) {
	r := newRig(t)
	web := r.register("webuser")

	c := r.call("POST", "/v1/device/code", nil, "")
	code, secret := c.body["code"].(string), c.body["device_secret"].(string)
	if c.status != 200 || len(code) != 6 || strings.ContainsAny(code, "01OI") || c.body["interval"].(float64) != 3 {
		t.Fatalf("code: %d %s", c.status, c.raw)
	}
	poll := map[string]string{"device_secret": secret}
	if s := r.call("POST", "/v1/device/poll", poll, "").status; s != 202 {
		t.Fatalf("pending poll: %d", s)
	}
	if s := r.call("POST", "/v1/device/approve", map[string]string{"code": code}, "").status; s != 401 {
		t.Fatalf("anonymous approve: %d", s)
	}
	// lower case and a dash are tolerated
	if s := r.call("POST", "/v1/device/approve", map[string]string{"code": strings.ToLower(code[:3]) + "-" + code[3:]}, web).status; s != 200 {
		t.Fatalf("approve: %d", s)
	}
	got := r.call("POST", "/v1/device/poll", poll, "")
	tok, _ := got.body["token"].(string)
	if got.status != 200 || tok == "" {
		t.Fatalf("approved poll: %d %s", got.status, got.raw)
	}
	if me := r.call("GET", "/v1/me", nil, tok); me.status != 200 || me.body["name"] != "webuser" {
		t.Fatalf("device token: %d %s", me.status, me.raw)
	}
	if s := r.call("POST", "/v1/device/poll", poll, "").status; s != 410 {
		t.Fatalf("token handed out twice: %d", s)
	}
	if s := r.call("POST", "/v1/device/approve", map[string]string{"code": code}, web).status; s != 404 {
		t.Fatalf("used code approved again: %d", s)
	}
}

func TestDeviceExpiryAndWrongCode(t *testing.T) {
	r := newRig(t)
	web := r.register("webuser")
	c := r.call("POST", "/v1/device/code", nil, "")
	code, secret := c.body["code"].(string), c.body["device_secret"].(string)
	if s := r.call("POST", "/v1/device/approve", map[string]string{"code": "ZZZZZZ"}, web).status; s != 404 {
		t.Fatalf("wrong code: %d", s)
	}
	if s := r.call("POST", "/v1/device/poll", map[string]string{"device_secret": "nope"}, "").status; s != 410 {
		t.Fatalf("bad secret: %d", s)
	}
	r.dev.mu.Lock()
	r.dev.byCode[code].expires = time.Now().Add(-time.Second)
	r.dev.mu.Unlock()
	if s := r.call("POST", "/v1/device/approve", map[string]string{"code": code}, web).status; s != 404 {
		t.Fatalf("expired code approved: %d", s)
	}
	if s := r.call("POST", "/v1/device/poll", map[string]string{"device_secret": secret}, "").status; s != 410 {
		t.Fatalf("expired poll: %d", s)
	}
}

func TestDeviceBruteForceLimited(t *testing.T) {
	r := newRig(t)
	web := r.register("webuser")
	last := 0
	for i := 0; i < 12; i++ {
		last = r.call("POST", "/v1/device/approve", map[string]string{"code": "AAAAAA"}, web).status
	}
	if last != 429 {
		t.Fatalf("no rate limit on approve: %d", last)
	}
}

func TestPage(t *testing.T) {
	r := newRig(t)
	p := r.call("GET", "/", nil, "")
	if p.status != 200 || !strings.Contains(string(p.raw), "Link a console") {
		t.Fatalf("page: %d", p.status)
	}
	if r.call("GET", "/nope", nil, "").status != 404 || r.call("GET", "/healthz", nil, "").status != 200 {
		t.Fatal("routing broken")
	}
	if c := browserCSP; !strings.Contains(c, "default-src 'self'") || !strings.Contains(c, "sha256-") {
		t.Fatal(c)
	}
}

func TestHTTPSOnlyBehindProxy(t *testing.T) {
	cfg := loadConfig()
	cfg.TrustProxy = true
	h := newAPI(cfg, nil, newHub(cfg, nil), 0).Handler()
	for proto, want := range map[string]int{"": 403, "http": 403, "https": 200} {
		req := httptest.NewRequest("GET", "/healthz", nil)
		if proto != "" {
			req.Header.Set("X-Forwarded-Proto", proto)
		}
		w := httptest.NewRecorder()
		h.ServeHTTP(w, req)
		if w.Code != want {
			t.Fatalf("X-Forwarded-Proto %q: %d, want %d", proto, w.Code, want)
		}
	}
}

func TestSignupPageNonce(t *testing.T) {
	r := newRig(t)
	resp, err := http.Get(r.api.URL + "/")
	if err != nil {
		t.Fatal(err)
	}
	defer resp.Body.Close()
	body, _ := io.ReadAll(resp.Body)
	m := regexp.MustCompile(`'nonce-([^']+)'`).FindStringSubmatch(resp.Header.Get("Content-Security-Policy"))
	if m == nil || !strings.Contains(string(body), `<script nonce="`+m[1]+`">`) || strings.Contains(string(body), "__NONCE__") {
		t.Fatalf("nonce missing or mismatched: %v", resp.Header.Get("Content-Security-Policy"))
	}
}
