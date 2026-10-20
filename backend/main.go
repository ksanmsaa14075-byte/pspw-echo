// SPDX-License-Identifier: GPL-3.0-or-later

// OrbiSkate backend: accounts, game sessions and a UDP relay (TURN-like) for the PS4 plugin.
package main

import (
	"context"
	"crypto/rand"
	"errors"
	"log"
	"net"
	"net/http"
	"os"
	"os/signal"
	"path/filepath"
	"strconv"
	"syscall"
	"time"
)

// loadKey returns the HMAC key of relay tickets, kept across restarts so tickets already handed out stay valid.
func loadKey(path string) ([]byte, error) {
	if k, err := os.ReadFile(path); err == nil && len(k) == 32 {
		return k, nil
	}
	if err := os.MkdirAll(filepath.Dir(path), 0o755); err != nil {
		return nil, err
	}
	k := make([]byte, 32)
	rand.Read(k)
	return k, os.WriteFile(path, k, 0o600)
}

func main() {
	cfg := loadConfig()
	key, err := loadKey(cfg.KeyPath)
	if err != nil {
		log.Fatal(err)
	}
	store, err := openStore(cfg.DBPath)
	if err != nil {
		log.Fatal(err)
	}
	hub := newHub(cfg, key)
	relay, err := listenRelay(hub, cfg.Host, cfg.RelayPort)
	if err != nil {
		log.Fatal(err)
	}
	auth := newAuth(store, cfg.TokenTTLDays)
	srv := &http.Server{
		Addr:              net.JoinHostPort(cfg.Host, strconv.Itoa(cfg.HTTPPort)),
		Handler:           newAPI(cfg, auth, hub, relay.port).Handler(),
		ReadHeaderTimeout: 10 * time.Second,
		ReadTimeout:       15 * time.Second,
		IdleTimeout:       30 * time.Second,
	}
	go func() {
		for range time.Tick(5 * time.Second) {
			hub.Sweep()
		}
	}()
	go func() {
		for range time.Tick(time.Hour) {
			store.purgeTokens()
		}
	}()
	go func() {
		log.Printf("orbiskate backend: http %d, relay udp %d", cfg.HTTPPort, relay.port)
		if err := srv.ListenAndServe(); !errors.Is(err, http.ErrServerClosed) {
			log.Fatal(err)
		}
	}()
	stop := make(chan os.Signal, 1)
	signal.Notify(stop, syscall.SIGINT, syscall.SIGTERM)
	<-stop
	ctx, cancel := context.WithTimeout(context.Background(), 5*time.Second)
	defer cancel()
	srv.Shutdown(ctx)
	relay.Close()
	store.Close()
}
