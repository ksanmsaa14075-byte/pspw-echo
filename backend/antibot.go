// SPDX-License-Identifier: GPL-3.0-or-later

package main

import (
	"bytes"
	"encoding/json"
	"errors"
	"io"
	"net/http"
	"net/url"
	"strings"
	"sync"
	"time"
)

// Registration needs a Cap (trycap.dev, self-hosted) token: only the web page can get one, by solving the widget.
// CAP_ENDPOINT is <instance>/<site key>, CAP_SECRET the key's secret. Unset: sign-ups are closed (fail closed).
type capCheck struct{ endpoint, secret string }

var errCaptchaDown = errors.New("captcha unavailable")

// verify reports whether the token is valid (and consumes it). An outage of the Cap server is an error, not a pass.
func (c *capCheck) verify(token string) (bool, error) {
	if c.endpoint == "" || c.secret == "" {
		return false, errCaptchaDown
	}
	if token == "" || len(token) > 512 {
		return false, nil
	}
	body, _ := json.Marshal(map[string]string{"secret": c.secret, "response": token})
	cl := http.Client{Timeout: 5 * time.Second}
	resp, err := cl.Post(strings.TrimRight(c.endpoint, "/")+"/siteverify", "application/json", bytes.NewReader(body))
	if err != nil {
		return false, errCaptchaDown
	}
	defer resp.Body.Close()
	var out struct{ Success bool }
	if json.NewDecoder(io.LimitReader(resp.Body, 1<<16)).Decode(&out) != nil {
		return false, errCaptchaDown
	}
	return out.Success, nil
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
