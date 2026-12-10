package main

import (
	"bufio"
	"encoding/hex"
	"encoding/json"
	"io"
	"log"
	"net"
	"net/http"
	"net/http/httptest"
	"net/netip"
	"os"
	"reflect"
	"strings"
	"testing"
	"time"
)

// Native fuzz targets for everything the coordinator reads from the network or the deny file:
// go test -run '^$' -fuzz FuzzX -fuzztime 3m. Their seeds are the golden vectors.

func goldenSeeds(f *testing.F) map[string][]byte {
	log.SetOutput(io.Discard)
	f.Cleanup(func() { log.SetOutput(os.Stderr) })
	b, err := os.ReadFile(goldenFile)
	if err != nil {
		f.Fatal(err)
	}
	out := map[string][]byte{}
	for _, line := range strings.Split(string(b), "\n") {
		if fl := strings.Fields(line); len(fl) == 2 && !strings.HasPrefix(line, "#") {
			if out[fl[0]], err = hex.DecodeString(fl[1]); err != nil {
				f.Fatal(err)
			}
		}
	}
	return out
}

func addGoldenSeeds(f *testing.F) {
	for _, b := range goldenSeeds(f) {
		f.Add(b)
	}
	f.Add(gHB.encode())
	f.Add(encodeGoodbye(gToken))
	f.Add(encodeProbe(msgProbeReply, gToken))
}

func printableASCII(s string) bool {
	for i := 0; i < len(s); i++ {
		if s[i] < 0x20 || s[i] > 0x7E {
			return false
		}
	}
	return true
}

func FuzzParseHeartbeat(f *testing.F) {
	addGoldenSeeds(f)
	f.Fuzz(func(t *testing.T, b []byte) {
		hb, err := parseHeartbeat(b)
		if err != nil {
			return
		}
		if hb.Name == "" || len(hb.Name) > maxName || len(hb.Map) > maxMap || len(hb.Build) > maxBuild ||
			!printableASCII(hb.Name+hb.Map+hb.Build) || strings.TrimSpace(hb.Name) != hb.Name {
			t.Fatalf("strings %q %q %q", hb.Name, hb.Map, hb.Build)
		}
		if hb.Max > maxPlayers || hb.Players > hb.Max || hb.Players < 0 {
			t.Fatalf("players %d/%d", hb.Players, hb.Max)
		}
		again, err := parseHeartbeat(hb.encode())
		if err != nil || again != hb {
			t.Fatalf("round trip: %v\n%+v\n%+v", err, hb, again)
		}
	})
}

func FuzzParseSmall(f *testing.F) {
	addGoldenSeeds(f)
	f.Fuzz(func(t *testing.T, b []byte) {
		if tok, err := parseGoodbye(b); err == nil && string(encodeGoodbye(tok)) != string(b[:goodbyeSize]) {
			t.Fatalf("goodbye %x", b)
		}
		if tok, err := parseProbe(b, msgProbeReply); err == nil && string(encodeProbe(msgProbeReply, tok)) != string(b[:probeSize]) {
			t.Fatalf("probe reply %x", b)
		}
		// What the coordinator sends, read back as the game reads it
		if a, err := parseAck(b); err == nil && b[9]&^(ackReachable|ackListed) == 0 {
			if got := a.encode(); string(got) != string(b[:ackSize]) {
				t.Fatalf("ack %x, again %x", b, got)
			}
		}
		if n, c, err := parseCookie(b); err == nil && string(encodeCookie(n, c)) != string(b[:cookieSize]) {
			t.Fatalf("cookie %x", b)
		}
	})
}

// checkRegistry fails t when the registry's indexes disagree or pass their caps.
func checkRegistry(t *testing.T, r *registry) {
	r.mu.Lock()
	defer r.mu.Unlock()
	if len(r.byProbe) != len(r.byAddr) || len(r.byAddr) > r.cfg.MaxListings {
		t.Fatalf("%d by address, %d by probe, cap %d", len(r.byAddr), len(r.byProbe), r.cfg.MaxListings)
	}
	perIP := map[netip.Addr]int{}
	for a, l := range r.byAddr {
		if l.Addr != a || r.byProbe[l.ProbeToken] != l {
			t.Fatalf("listing at %v: indexes disagree", a)
		}
		perIP[a.Addr()]++
	}
	if !reflect.DeepEqual(perIP, r.perIP) {
		t.Fatalf("per IP %v, counted %v", r.perIP, perIP)
	}
	for ip, n := range perIP {
		if n > r.cfg.MaxPerIP {
			t.Fatalf("%v has %d listings", ip, n)
		}
	}
}

// fuzzUDP is a udpServer whose answers go to sinks on loopback, the only sources the fuzz packets come from.
type fuzzUDP struct {
	conn, probe *net.UDPConn
	sinks       []*net.UDPConn
	from        []netip.AddrPort
}

func newFuzzUDP(f *testing.F) *fuzzUDP {
	u := &fuzzUDP{}
	listen := func(ip string) *net.UDPConn {
		c, err := net.ListenUDP("udp", net.UDPAddrFromAddrPort(netip.MustParseAddrPort(ip+":0")))
		if err != nil {
			f.Fatal(err)
		}
		return c
	}
	u.conn, u.probe = listen("127.0.0.1"), listen("127.0.0.1")
	for _, ip := range []string{"127.0.0.1", "127.0.0.1", "127.0.0.2", "127.0.0.3"} {
		c := listen(ip)
		u.sinks = append(u.sinks, c)
		u.from = append(u.from, c.LocalAddr().(*net.UDPAddr).AddrPort())
	}
	f.Cleanup(func() {
		u.conn.Close()
		u.probe.Close()
		for _, c := range u.sinks {
			c.Close()
		}
	})
	return u
}

func (u *fuzzUDP) server() *udpServer {
	return &udpServer{reg: newRegistry(registryConfig{TTL: time.Minute, ProbeInterval: time.Minute, MaxPerIP: 2, MaxListings: 3}),
		lim: newIPLimiter(1e6, 1e6, 4), proven: newStrictLimiter(1e6, 1e6, 4, 64), cookies: newCookieJar(), conn: u.conn, probe: u.probe,
		interval: 10 * time.Second}
}

// cookieAt is where a heartbeat's cookie starts, or -1.
func cookieAt(b []byte) int {
	at := 15
	for i := 0; i < 3; i++ {
		if len(b) <= at {
			return -1
		}
		at += 1 + int(b[at])
	}
	if len(b) < at+8 {
		return -1
	}
	return at
}

// FuzzHandle feeds the UDP server a sequence of packets: a selector byte (bits 0-1 the source, bit 2 a valid cookie
// put in, bit 3 a listing's token put in, bits 4-5 a minute later), a length byte, the packet.
func FuzzHandle(f *testing.F) {
	u := newFuzzUDP(f)
	g := goldenSeeds(f)
	f.Add(append([]byte{4, byte(len(g["heartbeat"]))}, g["heartbeat"]...))
	seq := []byte{}
	for _, m := range []struct {
		sel byte
		b   []byte
	}{{4, g["heartbeat"]}, {4, g["heartbeat"]}, {12 | 1, g["heartbeat"]}, {4 | 2, g["heartbeat"]}, {8 | 1, encodeGoodbye(gToken)},
		{8, encodeGoodbye(gToken)}} {
		seq = append(append(seq, m.sel, byte(len(m.b))), m.b...)
	}
	f.Add(seq)
	f.Fuzz(func(t *testing.T, in []byte) {
		s := u.server()
		now := time.Now()
		for len(in) >= 2 {
			sel, n := in[0], int(in[1])
			if n > len(in)-2 {
				n = len(in) - 2
			}
			b := append([]byte(nil), in[2:2+n]...)
			in = in[2+n:]
			from := u.from[sel&3]
			s.reg.mu.Lock()
			var l *listing
			for _, x := range s.reg.byAddr {
				if l == nil || x.Addr.Compare(l.Addr) < 0 {
					l = x
				}
			}
			s.reg.mu.Unlock()
			switch packetType(b) {
			case msgHeartbeat:
				if at := cookieAt(b); at >= 0 && sel&4 != 0 {
					c := s.cookies.cookie(from, now)
					copy(b[at:], c[:])
				}
			case msgGoodbye:
				if len(b) >= goodbyeSize && sel&8 != 0 && l != nil {
					copy(b[5:], l.Token[:])
				}
			}
			s.handle(b, from)
			if later := time.Duration(sel>>4&3) * time.Minute; later > 0 {
				s.reg.tick(now.Add(later))
			}
			checkRegistry(t, s.reg)
		}
	})
}

// FuzzHTTP sends a request line and an X-Real-IP header from a trusted proxy. One game is listed.
func FuzzHTTP(f *testing.F) {
	log.SetOutput(io.Discard)
	f.Cleanup(func() { log.SetOutput(os.Stderr) })
	for _, p := range []string{"/servers", "/Servers", "/servers/", "/servers/x", "/%73ervers", "/x/../servers", "//servers", "/code/K7Q2MX"} {
		f.Add(p, "198.51.100.7")
	}
	f.Add("/servers", "::ffff:198.51.100.7")
	f.Add("/servers", " 2001:db8::1%eth0 ")
	f.Fuzz(func(t *testing.T, path, realIP string) {
		raw := "GET " + path + " HTTP/1.1\r\nHost: x\r\nX-Real-IP: " + realIP + "\r\n\r\n"
		req, err := http.ReadRequest(bufio.NewReader(strings.NewReader(raw)))
		if err != nil {
			return
		}
		req.RemoteAddr = "127.0.0.1:4000"
		reg := newRegistry(registryConfig{TTL: time.Minute, ProbeInterval: time.Minute, MaxPerIP: 4, MaxListings: 10})
		_, p, err := reg.heartbeat(netip.MustParseAddrPort("203.0.113.5:27920"), heartbeat{Name: "Sunday game", Max: 6}, time.Now())
		if err != nil || !reg.probeReply(p.Addr, p.Token, time.Now()) {
			t.Fatal(err)
		}
		api := &httpAPI{reg: reg, lim: newIPLimiter(1e6, 1e6, 16), realIPHeader: "X-Real-IP",
			trusted: []netip.Prefix{netip.MustParsePrefix("127.0.0.0/8")}}
		if ip := api.clientIP(req); !ip.IsValid() || ip.Is4In6() {
			t.Fatalf("client IP %v from %q", ip, realIP)
		}
		w := httptest.NewRecorder()
		api.handler().ServeHTTP(w, req)
		switch w.Code {
		case http.StatusOK:
			var list []Entry
			if err := json.Unmarshal(w.Body.Bytes(), &list); err != nil || len(list) != 1 || list[0].Address != "203.0.113.5:27920" {
				t.Fatalf("%q: %v %s", path, err, w.Body.Bytes())
			}
		case http.StatusNotFound, http.StatusMovedPermanently, http.StatusTemporaryRedirect, http.StatusPermanentRedirect,
			http.StatusMethodNotAllowed, http.StatusBadRequest:
		default:
			t.Fatalf("%q: status %d", path, w.Code)
		}
	})
}

func FuzzDeny(f *testing.F) {
	f.Add("# comment\n\n203.0.113.0/24\n2001:db8::1\nBadWord\n")
	f.Add("::ffff:198.51.100.7\n10.0.0.1/8\n  spaced word  \n#x\n\r\n")
	f.Add("fe80::1%eth0\n1.2.3.4/33\n0.0.0.0/0\n")
	f.Fuzz(func(t *testing.T, s string) {
		d, err := parseDeny(strings.NewReader(s))
		if err != nil {
			return
		}
		for _, p := range d.prefixes {
			if !p.IsValid() || p != p.Masked() {
				t.Fatalf("prefix %v", p)
			}
			if !d.denied(p.Addr(), "") {
				t.Fatalf("%q: %v not denied by its own prefix", s, p.Addr())
			}
		}
		for _, w := range d.words {
			if w == "" || w != strings.TrimSpace(w) || strings.HasPrefix(w, "#") {
				t.Fatalf("word %q", w)
			}
			if !d.denied(netip.MustParseAddr("192.0.2.1"), "a "+w+" b") {
				t.Fatalf("%q: name with %q not denied", s, w)
			}
		}
	})
}
