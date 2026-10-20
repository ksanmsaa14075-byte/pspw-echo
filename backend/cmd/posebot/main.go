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
	"net"
	"net/http"
	"os"
	"strconv"
	"time"
)

const poseMagic = 0x50 // first payload byte of a pose datagram (plugin: src/features/multiplayer/pose_sync.c)

var base string
var token string

func call(method, path string, in, out any) {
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
		log.Fatal(err)
	}
	defer res.Body.Close()
	b, _ := io.ReadAll(res.Body)
	if res.StatusCode >= 300 {
		log.Fatalf("%s %s -> %d %s", method, path, res.StatusCode, b)
	}
	if out != nil {
		if err := json.Unmarshal(b, out); err != nil {
			log.Fatal(err)
		}
	}
}

func main() {
	if len(os.Args) < 2 {
		log.Fatal("usage: posebot <api base url>")
	}
	base = os.Args[1]
	var reg struct{ Token string }
	call("POST", "/v1/register", map[string]string{"name": "posebot" + strconv.Itoa(int(time.Now().Unix()%100000)), "password": "posebot-password"}, &reg)
	token = reg.Token
	var list []struct {
		ID                int
		Capacity, Players int
		Name              string
	}
	call("GET", "/v1/sessions", nil, &list)
	id := -1
	for _, s := range list {
		if s.Players < s.Capacity {
			id = s.ID
			log.Printf("joining session %d %q (%d/%d)", s.ID, s.Name, s.Players, s.Capacity)
			break
		}
	}
	if id < 0 {
		log.Fatal("no open session: start the game first")
	}
	var j struct {
		Slot  int
		Relay struct {
			Host   string
			Port   int
			Ticket string
		}
	}
	call("POST", fmt.Sprintf("/v1/sessions/%d/join", id), map[string]string{}, &j)
	ticket, err := base64.RawURLEncoding.DecodeString(j.Relay.Ticket)
	if err != nil {
		log.Fatal(err)
	}
	conn, err := net.Dial("udp", net.JoinHostPort(j.Relay.Host, strconv.Itoa(j.Relay.Port)))
	if err != nil {
		log.Fatal(err)
	}
	hello := append([]byte{0xA5, 1, 0, 0xFF, 0, 0, 0, 0}, ticket...)
	buf := make([]byte, 1600)
	var peer uint32
	for try := 0; ; try++ {
		if try == 5 {
			log.Fatal("no ack from the relay")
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
	var lastSeq = -1
	tick, kt := time.Now(), time.Now()
	for {
		conn.SetReadDeadline(time.Now().Add(200 * time.Millisecond))
		if n, err := conn.Read(buf); err == nil && n > 8 && buf[1] == 3 {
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
		if time.Since(kt) > 5*time.Second {
			keep(4)
			kt = time.Now()
		}
		if time.Since(tick) >= 2*time.Second {
			log.Printf("rx %d datagrams %d B (%d key parts, %d bad, %d pose seq gaps) in %.1fs", dgrams, bytesIn, keys, bad, gaps, time.Since(tick).Seconds())
			dgrams, bytesIn, keys, bad, gaps, tick = 0, 0, 0, 0, 0, time.Now()
		}
	}
}
