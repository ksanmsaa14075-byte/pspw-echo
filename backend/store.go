// SPDX-License-Identifier: GPL-3.0-or-later

package main

import (
	"database/sql"
	"errors"
	"os"
	"path/filepath"
	"strings"
	"time"

	_ "modernc.org/sqlite"
)

var errNameTaken = errors.New("name taken")

// Store keeps accounts and login tokens in SQLite. Sessions and relay state live in memory.
type Store struct{ db *sql.DB }

type accountRow struct {
	ID     uint32
	Name   string
	Salt   []byte
	Hash   []byte
	Banned bool
}

func openStore(path string) (*Store, error) {
	if err := os.MkdirAll(filepath.Dir(path), 0o755); err != nil {
		return nil, err
	}
	db, err := sql.Open("sqlite", "file:"+path+
		"?_pragma=journal_mode(WAL)&_pragma=synchronous(NORMAL)&_pragma=busy_timeout(5000)&_pragma=foreign_keys(1)")
	if err != nil {
		return nil, err
	}
	db.SetMaxOpenConns(4)
	_, err = db.Exec(`
		CREATE TABLE IF NOT EXISTS accounts (
			id INTEGER PRIMARY KEY,
			name TEXT NOT NULL UNIQUE COLLATE NOCASE,
			salt BLOB NOT NULL,
			hash BLOB NOT NULL,
			banned INTEGER NOT NULL DEFAULT 0,
			created INTEGER NOT NULL,
			last_login INTEGER NOT NULL
		);
		CREATE TABLE IF NOT EXISTS tokens (
			hash BLOB PRIMARY KEY,
			account INTEGER NOT NULL REFERENCES accounts(id) ON DELETE CASCADE,
			expires INTEGER NOT NULL
		) WITHOUT ROWID;
		CREATE INDEX IF NOT EXISTS tokens_account ON tokens(account);`)
	return &Store{db}, err
}

func (s *Store) Close() error { return s.db.Close() }

func (s *Store) createAccount(name string, salt, hash []byte) (uint32, error) {
	now := time.Now().Unix()
	r, err := s.db.Exec(`INSERT INTO accounts (name, salt, hash, created, last_login) VALUES (?, ?, ?, ?, ?)`,
		name, salt, hash, now, now)
	if err != nil {
		if strings.Contains(err.Error(), "UNIQUE") {
			return 0, errNameTaken
		}
		return 0, err
	}
	id, err := r.LastInsertId()
	return uint32(id), err
}

func (s *Store) accountByName(name string) (*accountRow, error) {
	var a accountRow
	err := s.db.QueryRow(`SELECT id, name, salt, hash, banned FROM accounts WHERE name = ?`, name).
		Scan(&a.ID, &a.Name, &a.Salt, &a.Hash, &a.Banned)
	if errors.Is(err, sql.ErrNoRows) {
		return nil, nil
	}
	return &a, err
}

func (s *Store) touchLogin(id uint32) {
	s.db.Exec(`UPDATE accounts SET last_login = ? WHERE id = ?`, time.Now().Unix(), id)
}

func (s *Store) insertToken(hash []byte, account uint32, expires time.Time) error {
	_, err := s.db.Exec(`INSERT INTO tokens (hash, account, expires) VALUES (?, ?, ?)`, hash, account, expires.Unix())
	return err
}

func (s *Store) deleteToken(hash []byte) { s.db.Exec(`DELETE FROM tokens WHERE hash = ?`, hash) }

// tokenOwner returns nil for an unknown or expired token, or a banned account.
func (s *Store) tokenOwner(hash []byte) (*Account, error) {
	var a Account
	var banned bool
	err := s.db.QueryRow(`SELECT a.id, a.name, a.banned FROM tokens t JOIN accounts a ON a.id = t.account
		WHERE t.hash = ? AND t.expires > ?`, hash, time.Now().Unix()).Scan(&a.ID, &a.Name, &banned)
	if errors.Is(err, sql.ErrNoRows) || banned {
		return nil, nil
	}
	return &a, err
}

func (s *Store) purgeTokens() { s.db.Exec(`DELETE FROM tokens WHERE expires <= ?`, time.Now().Unix()) }
