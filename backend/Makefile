# SPDX-License-Identifier: GPL-3.0-or-later
# Go from tools/go-dl/go (a local toolchain, ignored by git) or from PATH.
GO ?= $(shell test -x ../tools/go-dl/go/bin/go && echo ../tools/go-dl/go/bin/go || echo go)

.PHONY: test dist dist-bot run
test:
	$(GO) vet ./... && $(GO) test -race -count=1 ./...

# Static linux binary for the egg (BINARY_URL): dist/orbiskate-backend-linux-amd64
dist:
	CGO_ENABLED=0 GOOS=linux GOARCH=amd64 $(GO) build -trimpath -ldflags="-s -w" -o dist/orbiskate-backend-linux-amd64 .

# Test bot (same egg, BINARY_URL = this file): dist/orbiskate-posebot-linux-amd64
dist-bot:
	CGO_ENABLED=0 GOOS=linux GOARCH=amd64 $(GO) build -trimpath -ldflags="-s -w" -o dist/orbiskate-posebot-linux-amd64 ./cmd/posebot

run:
	$(GO) run .
