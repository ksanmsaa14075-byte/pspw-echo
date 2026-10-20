// posebot joins the first open session as a second player and reports the pose datagrams the relay forwards to it
// (step S2 of notes/re/multiplayer_00_plan.md: one console is enough to test the sender).
//
//	go run ./cmd/posebot https://api.orbiskate.interverti.fr
package main

import (
	"bytes"
	"encoding/base64"
	"encoding/binary"
	"encoding/json"
	"fmt"
	"io"
	"log"
	"math"
	"net"
	"net/http"
	"os"
	"strconv"
	"time"
)

const poseMagic = 0x50 // first payload byte of a pose datagram (plugin: src/features/multiplayer/pose_sync.c)

var base string
var token string

func call(method, path string, in, out any) error {
	var body io.Reader
	if in != nil {
		b, _ := json.Marshal(in)
		body = bytes.NewReader(b)
	}
	req, _ := http.NewRequest(method, base+path, body)
	req.Header.Set("Content-Type", "application/json")
	if token != "" {
		req.Header.Set("Authorization", "Bearer "+token)
	}
	res, err := http.DefaultClient.Do(req)
	if err != nil {
		return err
	}
	defer res.Body.Close()
	b, _ := io.ReadAll(res.Body)
	if res.StatusCode >= 300 {
		return fmt.Errorf("%s %s -> %d %s", method, path, res.StatusCode, b)
	}
	if out != nil {
		return json.Unmarshal(b, out)
	}
	return nil
}

func main() {
	base = "https://api.orbiskate.interverti.fr"
	if v := os.Getenv("API_URL"); v != "" {
		base = v
	}
	if len(os.Args) > 1 {
		base = os.Args[1]
	}
	// Runs forever (as a second Calagopus server with this binary as BINARY_URL): joins an open session, leaves it after
	// its session is gone, looks again. A new account on every start; ponytail: no cleanup of old posebot accounts.
	for {
		if err := register(); err != nil {
			log.Print(err)
			time.Sleep(10 * time.Second)
			continue
		}
		for {
			if err := runSession(); err != nil {
				log.Print(err)
			}
			time.Sleep(5 * time.Second)
		}
	}
}

func register() error {
	var reg struct{ Token string }
	err := call("POST", "/v1/register", map[string]string{"name": "posebot" + strconv.Itoa(int(time.Now().Unix()%100000)), "password": "posebot-password"}, &reg)
	token = reg.Token
	return err
}

func runSession() error {
	var list []struct {
		ID                int
		Capacity, Players int
		Name              string
	}
	if err := call("GET", "/v1/sessions", nil, &list); err != nil {
		return err
	}
	id := -1
	for _, s := range list {
		if s.Players < s.Capacity {
			id = s.ID
			log.Printf("joining session %d %q (%d/%d)", s.ID, s.Name, s.Players, s.Capacity)
			break
		}
	}
	if id < 0 {
		return nil
	}
	var j struct {
		Slot  int
		Relay struct {
			Host   string
			Port   int
			Ticket string
		}
	}
	if err := call("POST", fmt.Sprintf("/v1/sessions/%d/join", id), map[string]string{}, &j); err != nil {
		return err
	}
	defer call("POST", fmt.Sprintf("/v1/sessions/%d/leave", id), map[string]string{}, nil)
	ticket, err := base64.RawURLEncoding.DecodeString(j.Relay.Ticket)
	if err != nil {
		return err
	}
	conn, err := net.Dial("udp", net.JoinHostPort(j.Relay.Host, strconv.Itoa(j.Relay.Port)))
	if err != nil {
		return err
	}
	defer conn.Close()
	hello := append([]byte{0xA5, 1, 0, 0xFF, 0, 0, 0, 0}, ticket...)
	buf := make([]byte, 1600)
	var peer uint32
	for try := 0; ; try++ {
		if try == 5 {
			return fmt.Errorf("no ack from the relay %s:%d", j.Relay.Host, j.Relay.Port)
		}
		conn.Write(hello)
		conn.SetReadDeadline(time.Now().Add(time.Second))
		if n, err := conn.Read(buf); err == nil && n >= 8 && buf[1] == 2 {
			peer = binary.LittleEndian.Uint32(buf[4:8])
			break
		}
	}
	log.Printf("in session %d as slot %d (peer %d)", id, j.Slot, peer)
	keep := func(t byte) {
		p := []byte{0xA5, t, byte(j.Slot), 0xFF, 0, 0, 0, 0}
		binary.LittleEndian.PutUint32(p[4:], peer)
		conn.Write(p)
	}
	var dgrams, bytesIn, keys, bad, gaps int
	lastSeq := -1
	checked := time.Now()
	tick, kt, heard, sent := time.Now(), time.Now(), time.Now(), time.Now()
	var seq uint16
	for {
		conn.SetReadDeadline(time.Now().Add(200 * time.Millisecond))
		if n, err := conn.Read(buf); err == nil && n > 8 && buf[1] == 3 {
			heard = time.Now()
			p := buf[8:n]
			dgrams++
			bytesIn += n
			if len(p) < 6 || p[0] != poseMagic {
				bad++
			} else {
				if p[1]&1 != 0 {
					keys++
				}
				if seq := int(binary.LittleEndian.Uint16(p[2:])); seq != lastSeq {
					if lastSeq >= 0 && seq != (lastSeq+1)&0xffff {
						gaps++
					}
					lastSeq = seq
				}
			}
		}
		if time.Since(sent) >= time.Second { // one fake pose: part 0 + root (identity, x=1 m) + bone 5, so the console's decoder gets exercised
			sent = time.Now()
			seq++
			p := make([]byte, 6+64+9)
			p[0], p[1] = poseMagic, 7
			binary.LittleEndian.PutUint16(p[2:], seq)
			binary.LittleEndian.PutUint16(p[4:], 1)
			for i := 0; i < 4; i++ {
				binary.LittleEndian.PutUint32(p[6+20*i:], math.Float32bits(1))
			}
			binary.LittleEndian.PutUint32(p[6+48:], math.Float32bits(1))
			binary.LittleEndian.PutUint16(p[6+64:], 5)
			d := append([]byte{0xA5, 3, byte(j.Slot), 0xFF, 0, 0, 0, 0}, p...)
			binary.LittleEndian.PutUint32(d[4:], peer)
			conn.Write(d)
		}
		if time.Since(kt) > 5*time.Second {
			keep(4)
			kt = time.Now()
		}
		if time.Since(tick) >= 2*time.Second {
			log.Printf("rx %d datagrams %d B (%d key parts, %d bad, %d pose seq gaps) in %.1fs", dgrams, bytesIn, keys, bad, gaps, time.Since(tick).Seconds())
			dgrams, bytesIn, keys, bad, gaps, tick = 0, 0, 0, 0, 0, time.Now()
		}
		if time.Since(heard) > 30*time.Second && time.Since(checked) > 30*time.Second { // silence is normal while the console sees no peer; leave only when the session is gone
			checked = time.Now()
			var list []struct{ ID int }
			if err := call("GET", "/v1/sessions", nil, &list); err == nil {
				found := false
				for _, s := range list {
					found = found || s.ID == id
				}
				if !found {
					log.Print("session closed, leaving")
					return nil
				}
			}
		}
	}
}
