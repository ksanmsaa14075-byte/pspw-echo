// SPDX-License-Identifier: GPL-3.0-or-later

package main

import (
	"os"
	"strconv"
	"strings"
	"time"
)

// Config comes from the environment (the Pterodactyl egg sets these); every value has a default that runs on a dev machine.
type Config struct {
	Host     string
	HTTPPort int
	// UDP port of the relay.
	RelayPort int
	// Relay host given to clients. Empty: the host name of the API request that asked for it.
	PublicHost string
	DBPath     string
	KeyPath    string
	// Behind a reverse proxy (Nginx Proxy Manager): take the client IP from X-Forwarded-For.
	TrustProxy   bool
	MaxSessions  int
	MaxPlayers   int // at most 250: slot 0xff is the broadcast address
	TokenTTLDays int
	// Per peer: sustained packets/s and bytes/s the relay accepts (bursts of one second are allowed).
	PeerPPS int
	PeerBPS int
	// A peer that sent nothing for this long is dropped from its session.
	PeerIdle time.Duration
	// Cap captcha (https://cap.example/<site key>, secret) required to register; the optional proxycheck.io key (empty: no proxy check).
	CapEndpoint   string
	CapSecret     string
	ProxyCheckKey string
	// Account names (case-insensitive) allowed on /admin. Empty: nobody.
	AdminAccounts map[string]bool
}

func env(key, fallback string) string {
	if v, ok := os.LookupEnv(key); ok && v != "" {
		return v
	}
	return fallback
}

func envInt(key string, fallback int) int {
	if n, err := strconv.Atoi(env(key, "")); err == nil {
		return n
	}
	return fallback
}

func loadConfig() Config {
	c := Config{
		Host: env("HOST", "0.0.0.0"),
		// SERVER_PORT is the primary allocation on Pterodactyl / Calagopus.
		HTTPPort:      envInt("HTTP_PORT", envInt("SERVER_PORT", 8080)),
		RelayPort:     envInt("RELAY_PORT", 7777),
		PublicHost:    env("PUBLIC_HOST", ""),
		DBPath:        env("DB_PATH", "data/orbiskate.db"),
		KeyPath:       env("KEY_PATH", "data/relay.key"),
		TrustProxy:    env("TRUST_PROXY", "0") == "1",
		MaxSessions:   envInt("MAX_SESSIONS", 2000),
		MaxPlayers:    min(envInt("MAX_PLAYERS", 250), 250),
		TokenTTLDays:  envInt("TOKEN_TTL_DAYS", 30),
		PeerPPS:       envInt("PEER_PPS", 200),
		PeerBPS:       envInt("PEER_BPS", 400_000),
		PeerIdle:      time.Duration(envInt("PEER_IDLE_MS", 15_000)) * time.Millisecond,
		CapEndpoint:   env("CAP_ENDPOINT", ""),
		CapSecret:     env("CAP_SECRET", ""),
		ProxyCheckKey: env("PROXYCHECK_KEY", ""),
		AdminAccounts: map[string]bool{},
	}
	for _, n := range strings.Split(env("ADMIN_ACCOUNTS", ""), ",") {
		if n = strings.ToLower(strings.TrimSpace(n)); n != "" {
			c.AdminAccounts[n] = true
		}
	}
	return c
}
