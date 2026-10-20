// SPDX-License-Identifier: GPL-3.0-or-later

package main

import (
	"crypto/hmac"
	"crypto/sha256"
	"encoding/binary"
)

// Relay ticket: what the API hands a player so the relay accepts their first UDP packet.
// u32 account | u32 session | u8 slot | u32 expiry (unix seconds) | 16-byte truncated HMAC-SHA256.
const ticketLen = 29

type ticket struct {
	account, session uint32
	slot             uint8
	exp              uint32
}

func ticketMAC(key, body []byte) []byte {
	m := hmac.New(sha256.New, key)
	m.Write(body)
	return m.Sum(nil)[:16]
}

func makeTicket(key []byte, t ticket) []byte {
	b := make([]byte, ticketLen)
	binary.LittleEndian.PutUint32(b[0:], t.account)
	binary.LittleEndian.PutUint32(b[4:], t.session)
	b[8] = t.slot
	binary.LittleEndian.PutUint32(b[9:], t.exp)
	copy(b[13:], ticketMAC(key, b[:13]))
	return b
}

// readTicket reports false when the bytes are not a ticket made with key.
func readTicket(key, b []byte) (ticket, bool) {
	if len(b) != ticketLen || !hmac.Equal(ticketMAC(key, b[:13]), b[13:]) {
		return ticket{}, false
	}
	return ticket{
		account: binary.LittleEndian.Uint32(b[0:]),
		session: binary.LittleEndian.Uint32(b[4:]),
		slot:    b[8],
		exp:     binary.LittleEndian.Uint32(b[9:]),
	}, true
}
