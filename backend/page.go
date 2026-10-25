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

//go:embed banner.png
var bannerPNG []byte

const capWidgetURL = "https://cdn.jsdelivr.net/npm/cap-widget@0.1.58" // pinned; the page <script src> must match

// csp allows exactly the page's own inline <style> and <script>, by hash, plus extra directives.
// styles: the style-src value; the Cap widget injects its own <style> into its shadow root, which a hash would block.
func csp(page []byte, extra string) string { return cspStyle(page, extra, "", "") }

// scripts: the script-src value (default: the page's script hash). The Cap widget's instrumentation runs a different
// inline script in an iframe for every challenge, so a hash cannot allow it.
func cspStyle(page []byte, extra, styles, scripts string) string {
	h := func(tag string) string {
		s := string(page)
		i := strings.Index(s, "<"+tag+">") + len(tag) + 2
		sum := sha256.Sum256([]byte(s[i : i+strings.Index(s[i:], "</"+tag+">")]))
		return "'sha256-" + base64.StdEncoding.EncodeToString(sum[:]) + "'"
	}
	if scripts == "" {
		scripts = h("script")
	}
	if styles == "" {
		styles = h("style")
	}
	return "default-src 'self'; script-src " + scripts + " " + extra + "; style-src " + styles +
		"; img-src 'self' data:; base-uri 'none'; form-action 'none'; frame-ancestors 'none'"
}

var browserCSP = csp(browserHTML, "")

// servePage serves the sign-up page with the Cap widget pointed at CAP_ENDPOINT.
// Without CAP_ENDPOINT the widget has nowhere to go and registering is closed anyway.
func (a *API) servePage() http.HandlerFunc {
	page := bytes.ReplaceAll(pageHTML, []byte("__CAP_ENDPOINT__"), []byte(html.EscapeString(a.cfg.CapEndpoint)))
	capOrigin := ""
	if u, err := url.Parse(a.cfg.CapEndpoint); err == nil && u.Host != "" {
		capOrigin = u.Scheme + "://" + u.Host
	}
	policy := cspStyle(pageHTML, "https://cdn.jsdelivr.net 'wasm-unsafe-eval'", "'self' 'unsafe-inline'", "'unsafe-inline'") +
		"; connect-src 'self' https://cdn.jsdelivr.net " + capOrigin + "; worker-src blob:"
	return func(w http.ResponseWriter, r *http.Request) { serveHTML(w, page, policy) }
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
