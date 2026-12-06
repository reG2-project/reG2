package main

import (
	"net"
	"net/netip"
	"testing"
	"time"

	"golang.org/x/time/rate"
)

func TestCookie(t *testing.T) {
	j := newCookieJar()
	now := time.Unix(1_000_000, 0)
	addr := netip.MustParseAddrPort("203.0.113.5:27920")
	c := j.cookie(addr, now)
	if !j.valid(addr, c, now) || !j.valid(addr, c, now.Add(cookieSlice)) {
		t.Fatal("cookie refused within its two slices")
	}
	if j.valid(addr, c, now.Add(3*cookieSlice)) {
		t.Fatal("old cookie accepted")
	}
	if j.valid(netip.MustParseAddrPort("203.0.113.5:27921"), c, now) || j.valid(netip.MustParseAddrPort("203.0.113.6:27920"), c, now) {
		t.Fatal("cookie accepted from another address")
	}
	if j.valid(addr, [8]byte{}, now) || newCookieJar().valid(addr, c, now) {
		t.Fatal("cookie of another key accepted")
	}
}

// testUDP returns a udpServer on loopback and a socket standing for a victim whose address spoofed packets carry.
func testUDP(t *testing.T) (*udpServer, *net.UDPConn) {
	conn, err := net.ListenUDP("udp", &net.UDPAddr{IP: net.IPv4(127, 0, 0, 1)})
	if err != nil {
		t.Fatal(err)
	}
	probe, err := net.ListenUDP("udp", &net.UDPAddr{IP: net.IPv4(127, 0, 0, 1)})
	if err != nil {
		t.Fatal(err)
	}
	victim, err := net.ListenUDP("udp", &net.UDPAddr{IP: net.IPv4(127, 0, 0, 1)})
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() { conn.Close(); probe.Close(); victim.Close() })
	s := &udpServer{reg: newRegistry(registryConfig{TTL: time.Minute, ProbeInterval: time.Minute, MaxPerIP: 4, MaxListings: 5000}),
		lim: newIPLimiter(10, 20, 1<<16), proven: newIPLimiter(10, 20, 1<<16), lastPunch: map[punchKey]time.Time{}, punchEvery: 2 * time.Second,
		ipMisses: newIPLimiter(1.0/20, 30, 1<<16), misses: rate.NewLimiter(200, 2000), cookies: newCookieJar(), conn: conn, probe: probe, interval: 10 * time.Second}
	return s, victim
}

func received(c *net.UDPConn) [][]byte {
	var out [][]byte
	buf := make([]byte, 1500)
	for {
		c.SetReadDeadline(time.Now().Add(200 * time.Millisecond))
		n, err := c.Read(buf)
		if err != nil {
			return out
		}
		out = append(out, append([]byte(nil), buf[:n]...))
	}
}

// A heartbeat spoofed from a victim's address, with a public port at the victim's real game server, gets the victim
// a cookie no larger than the heartbeat and nothing else: no listing, no probe.
func TestSpoofedHeartbeat(t *testing.T) {
	s, victim := testUDP(t)
	va := victim.LocalAddr().(*net.UDPAddr).AddrPort()
	hb := heartbeat{Nonce: 5, PublicPort: va.Port(), Max: 6, Name: "Fake game", Build: "v0.9.0"}
	b := hb.encode()
	s.handle(b, va)
	hb.Cookie = [8]byte{1, 2, 3, 4, 5, 6, 7, 8}
	s.handle(hb.encode(), va)
	hb.Cookie = s.cookies.cookie(netip.MustParseAddrPort("127.0.0.1:1"), time.Now())
	s.handle(hb.encode(), va)
	got := received(victim)
	if len(got) != 3 {
		t.Fatalf("victim got %d datagrams, want 3 cookies", len(got))
	}
	for _, d := range got {
		if packetType(d) != msgCookie || len(d) > len(b) {
			t.Fatalf("victim got % x to a %d-byte heartbeat", d, len(b))
		}
	}
	if len(s.reg.byAddr) != 0 {
		t.Fatal("unproven heartbeat listed")
	}
	_, c, _ := parseCookie(got[0])
	hb.Cookie = c
	s.handle(hb.encode(), va)
	if len(s.reg.byAddr) != 1 {
		t.Fatal("heartbeat with its cookie not listed")
	}
}

func TestSpoofedFlood(t *testing.T) {
	s, _ := testUDP(t)
	hb := heartbeat{Max: 6, Name: "Flood", Build: "x"}
	for i := 0; i < 6000; i++ {
		hb.Cookie = [8]byte{byte(i), byte(i >> 8)}
		s.handle(hb.encode(), netip.AddrPortFrom(netip.AddrFrom4([4]byte{127, 1, byte(i >> 8), byte(i)}), 9))
	}
	if len(s.reg.byAddr) != 0 {
		t.Fatalf("%d spoofed listings", len(s.reg.byAddr))
	}
}

func TestIPv6HeartbeatRefused(t *testing.T) {
	s, _ := testUDP(t)
	from := netip.MustParseAddrPort("[::1]:27920")
	hb := heartbeat{Max: 6, Name: "v6", Build: "x", Cookie: s.cookies.cookie(from, time.Now())}
	s.handle(hb.encode(), from)
	if len(s.reg.byAddr) != 0 {
		t.Fatal("IPv6 heartbeat listed")
	}
}

// Junk "from" a server's IP spends that IP's unproven budget only: heartbeats with a valid cookie keep their own, and
// get the next cookie while theirs is still valid, so the flood never stops them.
func TestFloodFromServerIP(t *testing.T) {
	s, victim := testUDP(t)
	va := victim.LocalAddr().(*net.UDPAddr).AddrPort()
	hb := heartbeat{Nonce: 5, Max: 6, Name: "Alice", Build: "x", Cookie: s.cookies.cookie(va, time.Now().Add(-cookieSlice))}
	junk := netip.AddrPortFrom(va.Addr(), 9)
	for i := 0; i < 1000; i++ {
		s.handle([]byte{0}, junk)
		s.handle(heartbeat{Name: "junk"}.encode(), junk)
	}
	s.handle(hb.encode(), va)
	got := received(victim)
	var fresh [8]byte
	types := map[int]int{}
	for _, d := range got {
		types[packetType(d)]++
		if packetType(d) == msgCookie {
			_, fresh, _ = parseCookie(d)
		}
	}
	if len(got) != 3 || types[msgAck] != 1 || types[msgProbe] != 1 {
		t.Fatalf("victim got % x", got)
	}
	if !s.cookies.current(va, fresh, time.Now()) {
		t.Fatal("no fresh cookie with the ack of a previous minute's")
	}
}
