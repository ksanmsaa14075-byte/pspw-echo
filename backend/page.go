// SPDX-License-Identifier: GPL-3.0-or-later

package main

import (
	"bytes"
	"crypto/sha256"
	_ "embed"
	"encoding/base64"
	"html"
	"net/http"
	"net/url"
	"strings"
)

//go:embed page.html
var pageHTML []byte

//go:embed sessions.html
var browserHTML []byte

//go:embed admin.html
var adminHTML []byte

var adminCSP = csp(adminHTML)

//go:embed banner.png
var bannerPNG []byte

const capWidgetURL = "https://cdn.jsdelivr.net/npm/cap-widget@0.1.58" // pinned; the page <script src> must match

// tagHash is the CSP hash of the first <tag>...</tag> body of page.
func tagHash(page []byte, tag string) string {
	s := string(page)
	i := strings.Index(s, "<"+tag+">") + len(tag) + 2
	sum := sha256.Sum256([]byte(s[i : i+strings.Index(s[i:], "</"+tag+">")]))
	return "'sha256-" + base64.StdEncoding.EncodeToString(sum[:]) + "'"
}

// csp allows exactly the page's own inline <style> and <script>, by hash.
func csp(page []byte) string {
	return "default-src 'self'; script-src " + tagHash(page, "script") + "; style-src " + tagHash(page, "style") +
		"; img-src 'self' data:; base-uri 'none'; form-action 'none'; frame-ancestors 'none'"
}

var browserCSP = csp(browserHTML)

// servePage serves the sign-up page with the Cap widget pointed at CAP_ENDPOINT.
// Without CAP_ENDPOINT the widget has nowhere to go and registering is closed anyway.
// The Cap widget injects its own <style> and, for instrumentation, a different inline script per challenge: a hash cannot
// allow them, so each response carries a fresh nonce that the page hands to the widget (CAP_SCRIPT_NONCE, CAP_CSS_NONCE).
func (a *API) servePage() http.HandlerFunc {
	base := bytes.ReplaceAll(pageHTML, []byte("__CAP_ENDPOINT__"), []byte(html.EscapeString(a.cfg.CapEndpoint)))
	capOrigin := ""
	if u, err := url.Parse(a.cfg.CapEndpoint); err == nil && u.Host != "" {
		capOrigin = u.Scheme + "://" + u.Host
	}
	styleHash := tagHash(pageHTML, "style")
	return func(w http.ResponseWriter, r *http.Request) {
		nonce := base64.RawURLEncoding.EncodeToString(randBytes(16))
		policy := "default-src 'self'; script-src 'nonce-" + nonce + "' https://cdn.jsdelivr.net 'wasm-unsafe-eval' 'unsafe-eval'" + // unsafe-eval: Cap's instrumentation iframe evals its probes
			"; style-src " + styleHash + " 'nonce-" + nonce + "'; style-src-attr 'unsafe-inline'" +
			"; img-src 'self' data:; base-uri 'none'; form-action 'none'; frame-ancestors 'none'" +
			"; connect-src 'self' https://cdn.jsdelivr.net " + capOrigin + "; worker-src blob:"
		serveHTML(w, bytes.ReplaceAll(base, []byte("__NONCE__"), []byte(nonce)), policy)
	}
}

func serveBrowser(w http.ResponseWriter, r *http.Request) { serveHTML(w, browserHTML, browserCSP) }

func serveHTML(w http.ResponseWriter, body []byte, csp string) {
	hd := w.Header()
	hd.Set("Content-Type", "text/html; charset=utf-8")
	hd.Set("Content-Security-Policy", csp)
	hd.Set("X-Content-Type-Options", "nosniff")
	hd.Set("X-Frame-Options", "DENY")
	hd.Set("Referrer-Policy", "no-referrer")
	hd.Set("Cache-Control", "no-store")
	w.Write(body)
}

func serveBanner(w http.ResponseWriter, r *http.Request) {
	w.Header().Set("Content-Type", "image/png")
	w.Header().Set("Cache-Control", "public, max-age=86400")
	w.Header().Set("X-Content-Type-Options", "nosniff")
	w.Write(bannerPNG)
}
