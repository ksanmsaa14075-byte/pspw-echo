// SPDX-License-Identifier: GPL-3.0-or-later

package main

import (
	"crypto/sha256"
	_ "embed"
	"encoding/base64"
	"net/http"
	"strings"
)

//go:embed page.html
var pageHTML []byte

//go:embed sessions.html
var browserHTML []byte

//go:embed banner.png
var bannerPNG []byte

// CSP allows exactly the page's own inline <style> and <script>, by hash.
func csp(page []byte) string {
	h := func(tag string) string {
		s := string(page)
		i := strings.Index(s, "<"+tag+">") + len(tag) + 2
		sum := sha256.Sum256([]byte(s[i : i+strings.Index(s[i:], "</"+tag+">")]))
		return "'sha256-" + base64.StdEncoding.EncodeToString(sum[:]) + "'"
	}
	return "default-src 'self'; script-src " + h("script") + "; style-src " + h("style") +
		"; base-uri 'none'; form-action 'none'; frame-ancestors 'none'"
}

var pageCSP, browserCSP = csp(pageHTML), csp(browserHTML)

func servePage(w http.ResponseWriter, r *http.Request) { serveHTML(w, pageHTML, pageCSP) }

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
