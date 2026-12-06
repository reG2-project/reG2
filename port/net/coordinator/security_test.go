package main

import (
	"fmt"
	"net"
	"net/http/httptest"
	"net/netip"
	"testing"
	"time"

	"golang.org/x/time/rate"
)

// heartbeater sends a heartbeat each period (with the cookie round trip) and reports its acks.
func heartbeater(t *testing.T, coord *net.UDPAddr, hb heartbeat, period time.Duration, stop <-chan struct{}) <-chan ack {
	conn, err := net.ListenUDP("udp", &net.UDPAddr{IP: net.IPv4(127, 0, 0, 1)})
	if err != nil {
		t.Fatal(err)
	}
	acks := make(chan ack, 100)
	go func() {
		<-stop
		conn.Close()
	}()
	go func() {
		buf := make([]byte, 1500)
		for {
			n, _, err := conn.ReadFromUDP(buf)
			if err != nil {
				return
			}
			switch packetType(buf[:n]) {
			case msgAck:
				a, _ := parseAck(buf[:n])
				select {
				case acks <- a:
				default:
				}
			case msgCookie:
				_, hb.Cookie, _ = parseCookie(buf[:n])
				conn.WriteToUDP(hb.encode(), coord)
			}
		}
	}()
	go func() {
		for {
			conn.WriteToUDP(hb.encode(), coord)
			select {
			case <-stop:
				return
			case <-time.After(period):
			}
		}
	}()
	return acks
}

// Junk at 1000 a second "from" a server's IP doesn't starve its heartbeats, and once its listing is gone a heartbeat
// naming its code without the ack's proof gets another code.
func TestSpoofStarveThenClaimCode(t *testing.T) {
	cfg := testConfig()
	c := startTest(t, cfg)
	coord := c.udp.conn.LocalAddr().(*net.UDPAddr)
	stopVictim := make(chan struct{})
	victim := heartbeater(t, coord, heartbeat{Nonce: 1, Max: 6, Name: "Alice's game"}, cfg.Heartbeat, stopVictim)
	code := (<-victim).Code

	junk, _ := net.ListenUDP("udp", &net.UDPAddr{IP: net.IPv4(127, 0, 0, 1)})
	defer junk.Close()
	floodStop := make(chan struct{})
	go func() {
		for {
			select {
			case <-floodStop:
				return
			case <-time.After(time.Millisecond):
				junk.WriteToUDP([]byte{0}, coord)
			}
		}
	}()
	time.Sleep(500 * time.Millisecond)
	for len(victim) > 0 {
		<-victim
	}
	time.Sleep(cfg.Registry.TTL + time.Second)
	close(floodStop)
	if _, ok := c.udp.reg.lookup(code, time.Now()); !ok || len(victim) == 0 {
		t.Fatalf("the flood starved the server: listed %v, %d acks", ok, len(victim))
	}

	close(stopVictim)
	for _, ok := c.udp.reg.lookup(code, time.Now()); ok; _, ok = c.udp.reg.lookup(code, time.Now()) {
		time.Sleep(100 * time.Millisecond)
	}
	stopAtt := make(chan struct{})
	defer close(stopAtt)
	att := heartbeater(t, coord, heartbeat{Nonce: 2, Max: 6, Name: "Alice's game", Code: code, Proof: [8]byte{1}}, cfg.Heartbeat, stopAtt)
	if got := (<-att).Code; got == code {
		t.Fatal("code claimed without its proof")
	}
}

// One joiner IP gets one punch-to for a code per 2 s, however many of its ports ask: it can't keep a server punching
// a range of its ports. Each request still gets its reply.
func TestPunchPerIPAndCode(t *testing.T) {
	s, server := testUDP(t)
	sa := server.LocalAddr().(*net.UDPAddr).AddrPort()
	a, _, _ := s.reg.heartbeat(sa, heartbeat{Name: "g", Max: 6}, time.Now())
	ask := func(from string) {
		f := netip.MustParseAddrPort(from)
		s.handle(punchAsk{Nonce: 1, Code: a.Code, Cookie: s.cookies.cookie(f, time.Now())}.encode(), f)
	}
	for p := 0; p < 50; p++ {
		ask("127.0.0.9:" + string(rune('0'+p%10)) + "000")
	}
	ask("127.0.0.10:1000")
	got := 0
	for _, d := range received(server) {
		if packetType(d) == msgPunchTo {
			got++
		}
	}
	if got != 2 || s.punches.asked.Load() != 2 {
		t.Fatalf("%d punch-tos for 2 IPs", got)
	}
	for k := range s.lastPunch {
		s.lastPunch[k] = s.lastPunch[k].Add(-2 * time.Second)
	}
	ask("127.0.0.9:1000")
	if d := received(server); len(d) != 1 || packetType(d[0]) != msgPunchTo {
		t.Fatalf("no punch-to 2 s later: %d", len(d))
	}
}

// Once lookups from many IPs spend the global ceiling, unknown and known codes get the same answer, so the ceiling
// doesn't leave the known ones standing out.
func TestGlobalMissCapHidesHits(t *testing.T) {
	reg := newRegistry(registryConfig{TTL: time.Minute, ProbeInterval: time.Minute, MaxPerIP: 4, MaxListings: 10})
	a, _, _ := reg.heartbeat(netip.MustParseAddrPort("198.51.100.7:27920"), heartbeat{Name: "x", Max: 4, Flags: flagUnlisted}, time.Now())
	misses := newMissBudget()
	misses.global = rate.NewLimiter(0.001, 2000)
	h := (&httpAPI{reg: reg, lim: newIPLimiter(5, 20, 1<<16), realIPHeader: "X-Real-IP",
		trusted: []netip.Prefix{netip.MustParsePrefix("127.0.0.1/32")}, misses: misses}).handler()
	get := func(path, ip string) int {
		r := httptest.NewRequest("GET", path, nil)
		r.RemoteAddr = "127.0.0.1:1234"
		r.Header.Set("X-Real-IP", ip)
		w := httptest.NewRecorder()
		h.ServeHTTP(w, r)
		return w.Code
	}
	for i := 0; i < 150; i++ {
		for k := 0; k < 20; k++ {
			get("/code/22222"+string(codeAlphabet[k]), fmt.Sprintf("2001:db8:%x::1", i))
		}
	}
	ip := "2001:db8:ffff::1"
	if miss, hit := get("/code/333333", ip), get("/code/"+a.Code, ip); miss != hit {
		t.Fatalf("after the global ceiling: unknown code %d, the unlisted game's %d", miss, hit)
	}
}

// A full table of per-IP miss budgets refuses new IPs rather than evict one still spending, so an IP past its budget
// can't get a fresh one by filling the table (65536 /64s fit in one /48).
func TestMissLimiterNoEviction(t *testing.T) {
	l := newMissBudget().perIP
	now := time.Now()
	me := netip.MustParseAddr("2001:db8:1::1")
	for l.allow(me, now) {
	}
	for i := 0; i < 1<<18; i++ {
		l.allow(netip.AddrFrom16([16]byte{0x20, 0x01, 0x0d, 0xb9, byte(i >> 16), byte(i >> 8), byte(i), 15: 1}), now)
	}
	if got := l.tokens(me, now); got >= 1 {
		t.Fatalf("%.1f tokens back after 262144 other /64s", got)
	}
}
