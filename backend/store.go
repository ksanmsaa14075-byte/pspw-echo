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
	Tag    string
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
		CREATE INDEX IF NOT EXISTS tokens_account ON tokens(account);
		CREATE TABLE IF NOT EXISTS favorites (
			account INTEGER NOT NULL REFERENCES accounts(id) ON DELETE CASCADE,
			host INTEGER NOT NULL REFERENCES accounts(id) ON DELETE CASCADE,
			PRIMARY KEY (account, host)
		) WITHOUT ROWID;`)
	if err != nil {
		return nil, err
	}
	// Migration: tag column ("" or "creator"), added to databases created before it.
	var has int
	db.QueryRow(`SELECT COUNT(*) FROM pragma_table_info('accounts') WHERE name = 'tag'`).Scan(&has)
	if has == 0 {
		_, err = db.Exec(`ALTER TABLE accounts ADD COLUMN tag TEXT NOT NULL DEFAULT ''`)
	}
	return &Store{db}, err
}

var validTags = map[string]bool{"": true, "creator": true}

// adminRow is an account as the admin dashboard lists it.
type adminRow struct {
	ID     uint32 `json:"id"`
	Name   string `json:"name"`
	Tag    string `json:"tag"`
	Banned bool   `json:"banned"`
}

func (s *Store) searchAccounts(q string) ([]adminRow, error) {
	q = strings.NewReplacer(`\`, `\\`, "%", `\%`, "_", `\_`).Replace(q)
	rows, err := s.db.Query(`SELECT id, name, tag, banned FROM accounts WHERE name LIKE ? ESCAPE '\' ORDER BY name LIMIT 100`, "%"+q+"%")
	if err != nil {
		return nil, err
	}
	defer rows.Close()
	out := []adminRow{}
	for rows.Next() {
		var r adminRow
		if err := rows.Scan(&r.ID, &r.Name, &r.Tag, &r.Banned); err != nil {
			return nil, err
		}
		out = append(out, r)
	}
	return out, rows.Err()
}

// setTag reports false when the account does not exist.
func (s *Store) setTag(id uint32, tag string) (bool, error) {
	r, err := s.db.Exec(`UPDATE accounts SET tag = ? WHERE id = ?`, tag, id)
	if err != nil {
		return false, err
	}
	n, _ := r.RowsAffected()
	return n == 1, nil
}

// setBanned also revokes the account's tokens.
func (s *Store) setBanned(id uint32, banned bool) (bool, error) {
	r, err := s.db.Exec(`UPDATE accounts SET banned = ? WHERE id = ?`, banned, id)
	if err != nil {
		return false, err
	}
	if banned {
		s.db.Exec(`DELETE FROM tokens WHERE account = ?`, id)
	}
	n, _ := r.RowsAffected()
	return n == 1, nil
}

// tags maps account id -> tag for the tagged ones among ids.
func (s *Store) tags(ids []uint32) map[uint32]string {
	out := map[uint32]string{}
	for _, id := range ids {
		var t string
		if s.db.QueryRow(`SELECT tag FROM accounts WHERE id = ?`, id).Scan(&t) == nil && t != "" {
			out[id] = t
		}
	}
	return out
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
	err := s.db.QueryRow(`SELECT id, name, salt, hash, banned, tag FROM accounts WHERE name = ?`, name).
		Scan(&a.ID, &a.Name, &a.Salt, &a.Hash, &a.Banned, &a.Tag)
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
	err := s.db.QueryRow(`SELECT a.id, a.name, a.banned, a.tag FROM tokens t JOIN accounts a ON a.id = t.account
		WHERE t.hash = ? AND t.expires > ?`, hash, time.Now().Unix()).Scan(&a.ID, &a.Name, &banned, &a.Tag)
	if errors.Is(err, sql.ErrNoRows) || banned {
		return nil, nil
	}
	return &a, err
}

func (s *Store) purgeTokens() { s.db.Exec(`DELETE FROM tokens WHERE expires <= ?`, time.Now().Unix()) }

// addFavorite reports false when the host account does not exist.
func (s *Store) addFavorite(account, host uint32) (bool, error) {
	r, err := s.db.Exec(`INSERT OR IGNORE INTO favorites (account, host) SELECT ?, id FROM accounts WHERE id = ?`, account, host)
	if err != nil {
		return false, err
	}
	n, _ := r.RowsAffected()
	if n == 1 {
		return true, nil
	}
	var one int
	err = s.db.QueryRow(`SELECT 1 FROM favorites WHERE account = ? AND host = ?`, account, host).Scan(&one)
	return err == nil, nil // already there, or the host does not exist
}

func (s *Store) removeFavorite(account, host uint32) {
	s.db.Exec(`DELETE FROM favorites WHERE account = ? AND host = ?`, account, host)
}

func (s *Store) favorites(account uint32) ([]Account, error) {
	rows, err := s.db.Query(`SELECT a.id, a.name FROM favorites f JOIN accounts a ON a.id = f.host WHERE f.account = ? ORDER BY a.name`, account)
	if err != nil {
		return nil, err
	}
	defer rows.Close()
	out := []Account{}
	for rows.Next() {
		var a Account
		if err := rows.Scan(&a.ID, &a.Name); err != nil {
			return nil, err
		}
		out = append(out, a)
	}
	return out, rows.Err()
}
