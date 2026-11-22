// SPDX-License-Identifier: GPL-3.0-or-later

package main

import (
	"encoding/base64"
	"encoding/binary"
	"errors"
	"log"
	"net"
	"net/netip"
	"runtime"
	"time"
)

// Datagram: 8-byte header + payload.
//
//	[0] magic 0xA5   [1] type   [2] source slot   [3] destination slot   [4..7] peer id (u32 LE)
//	client -> relay: [2] unused, [3] destination slot or 0xFF (everyone else), [4..7] the peer id from the ack.
//	relay -> client: [2] sender's slot, [3] the destination the sender used, [4..7] 0.
//	HELLO(1)  payload = ticket; answered by ACK(2): [2] your slot, [3] session capacity, [4..7] your peer id.
//	DATA(3), KEEPALIVE(4, echoed), BYE(5), PING(6, no ticket, echoed), EVENT(7): payload [1 joined | 2 left | 3 you were kicked | 4 session closed | 5 host changed map | 6 host changed mods, slot].
const (
	magic         = 0xa5
	typeHello     = 1
	typeAck       = 2
	typeData      = 3
	typeKeepalive = 4
	typeBye       = 5
	typePing      = 6
	typeEvent     = 7
	evKicked      = 3
	evClosed      = 4
	evMap         = 5
	evMods        = 6
	broadcast     = 0xff
	maxDatagram   = 1500
)

var b64 = base64.RawURLEncoding

type Relay struct {
	hub  *Hub
	conn *net.UDPConn
	port int
}

func listenRelay(hub *Hub, host string, port int) (*Relay, error) {
	conn, err := net.ListenUDP("udp", &net.UDPAddr{IP: net.ParseIP(host), Port: port})
	if err != nil {
		return nil, err
	}
	conn.SetReadBuffer(4 << 20)
	conn.SetWriteBuffer(4 << 20)
	r := &Relay{hub: hub, conn: conn, port: conn.LocalAddr().(*net.UDPAddr).Port}
	hub.send = func(b []byte, to netip.AddrPort) { conn.WriteToUDPAddrPort(b, to) }
	// Several readers on one socket: the kernel hands each datagram to one of them.
	for range max(1, runtime.NumCPU()) {
		go r.serve()
	}
	return r, nil
}

func (r *Relay) Close() { r.conn.Close() }

func (r *Relay) serve() {
	buf := make([]byte, 2048)
	for {
		n, from, err := r.conn.ReadFromUDPAddrPort(buf)
		if err != nil {
			if errors.Is(err, net.ErrClosed) {
				return
			}
			log.Printf("relay read: %v", err)
			continue
		}
		r.handle(buf[:n], netip.AddrPortFrom(from.Addr().Unmap(), from.Port()))
	}
}

func (r *Relay) handle(b []byte, from netip.AddrPort) {
	if len(b) < 8 || b[0] != magic || len(b) > maxDatagram {
		return
	}
	h := r.hub
	switch b[1] {
	case typePing: // the reply is the request itself: never bigger, so no amplification
		h.send(b, from)
		return
	case typeHello:
		h.hello(b[8:], from, time.Now())
		return
	}
	v, ok := h.peers.Load(binary.LittleEndian.Uint32(b[4:]))
	if !ok {
		return
	}
	p := v.(*Peer)
	now := time.Now().UnixMilli()
	// The peer id is only a lookup key; the source address must match the one that sent a valid ticket.
	if p.addr != from || !p.allow(len(b), now, h.cfg.PeerPPS, h.cfg.PeerBPS) {
		return
	}
	p.last.Store(now)
	switch b[1] {
	case typeData:
		dst := b[3]
		b[2] = p.slot
		binary.LittleEndian.PutUint32(b[4:], 0)
		s := p.sess
		s.mu.RLock()
		if dst == broadcast {
			for _, q := range s.members {
				if q != nil && q.peer != nil && q.peer != p {
					h.send(b, q.peer.addr)
				}
			}
		} else if int(dst) < len(s.members) {
			if q := s.members[dst]; q != nil && q.peer != nil && q.peer != p {
				h.send(b, q.peer.addr)
			}
		}
		s.mu.RUnlock()
	case typeKeepalive:
		h.send(b, from)
	case typeBye:
		h.Bye(p)
	}
}
