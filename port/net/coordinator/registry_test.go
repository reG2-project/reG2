package main

import (
	"net/netip"
	"testing"
	"time"
)

var testCfg = registryConfig{TTL: 35 * time.Second, ProbeInterval: 30 * time.Second, MaxPerIP: 2, MaxListings: 3}

func TestCodes(t *testing.T) {
	seen := map[string]bool{}
	for i := 0; i < 10000; i++ {
		c := newCode()
		if !validCode(c) {
			t.Fatalf("invalid code %q", c)
		}
		seen[c] = true
	}
	if len(seen) < 9990 {
		t.Fatalf("only %d distinct codes out of 10000", len(seen))
	}
	for _, bad := range []string{"", "K7Q2M", "K7Q2MXX", "K7Q2M0", "K7Q2MI", "k7q2mx"} {
		if validCode(bad) {
			t.Errorf("%q accepted", bad)
		}
	}
}

func TestListingExpiry(t *testing.T) {
	r := newRegistry(testCfg)
	now := time.Unix(1000, 0)
	addr := netip.MustParseAddrPort("203.0.113.5:27920")
	a, p, err := r.heartbeat(addr, heartbeat{Name: "game", Max: 6}, now)
	if err != nil || p == nil || !validCode(a.Code) {
		t.Fatalf("first heartbeat: %v %v %q", err, p, a.Code)
	}
	a2, p2, _ := r.heartbeat(addr, heartbeat{Name: "game", Players: 2, Max: 6}, now.Add(20*time.Second))
	if a2.Code != a.Code || a2.Token != a.Token || p2 != nil {
		t.Fatal("a refresh must keep the code and token and not probe again")
	}
	if exp, _ := r.tick(now.Add(50 * time.Second)); len(exp) != 0 {
		t.Fatal("expired while heartbeats continue")
	}
	if e, ok := r.lookup(a.Code, now); !ok || e.Players != 2 {
		t.Fatalf("lookup: %v %+v", ok, e)
	}
	exp, _ := r.tick(now.Add(55 * time.Second))
	if len(exp) != 1 || exp[0] != a.Code {
		t.Fatalf("expired %v", exp)
	}
	if _, ok := r.lookup(a.Code, now); ok || len(r.list(now)) != 0 || len(r.perIP) != 0 || len(r.byProbe) != 0 {
		t.Fatal("expired listing still held")
	}
}

func TestListingCaps(t *testing.T) {
	r := newRegistry(testCfg)
	now := time.Unix(1000, 0)
	hb := heartbeat{Name: "g", Max: 6}
	ip := netip.MustParseAddr("203.0.113.5")
	for port := uint16(1); port <= 2; port++ {
		if _, _, err := r.heartbeat(netip.AddrPortFrom(ip, port), hb, now); err != nil {
			t.Fatal(err)
		}
	}
	if _, _, err := r.heartbeat(netip.AddrPortFrom(ip, 3), hb, now); err != errTooMany {
		t.Fatal("third listing from one IP accepted")
	}
	if _, _, err := r.heartbeat(netip.MustParseAddrPort("198.51.100.1:1"), hb, now); err != nil {
		t.Fatal(err)
	}
	if _, _, err := r.heartbeat(netip.MustParseAddrPort("198.51.100.2:1"), hb, now); err != errTooMany {
		t.Fatal("listing past the total cap accepted")
	}
}

func TestReachability(t *testing.T) {
	r := newRegistry(testCfg)
	now := time.Unix(1000, 0)
	addr := netip.MustParseAddrPort("203.0.113.5:27920")
	a, p, _ := r.heartbeat(addr, heartbeat{Name: "g", Max: 6}, now)
	if r.probeReply(netip.MustParseAddrPort("198.51.100.9:27920"), p.Token, now) {
		t.Fatal("reply from another IP accepted")
	}
	if r.probeReply(addr, [8]byte{1}, now) {
		t.Fatal("reply with a wrong token accepted")
	}
	if e, _ := r.lookup(a.Code, now); e.Reachable || e.Address != "" {
		t.Fatal("reachable before any reply")
	}
	if !r.probeReply(netip.MustParseAddrPort("203.0.113.5:40000"), p.Token, now) {
		t.Fatal("reply from the server's IP refused")
	}
	if e, _ := r.lookup(a.Code, now); !e.Reachable || e.Address != "203.0.113.5:27920" {
		t.Fatalf("not reachable after a reply: %+v", e)
	}
	// Heartbeats continue, probes go unanswered: reachable until two probes are missed.
	for s := 10; s <= 70; s += 10 {
		r.heartbeat(addr, heartbeat{Name: "g", Max: 6}, now.Add(time.Duration(s)*time.Second))
		r.tick(now.Add(time.Duration(s) * time.Second))
	}
	if e, _ := r.lookup(a.Code, now.Add(70*time.Second)); e.Reachable {
		t.Fatal("still reachable after missed probes")
	}
}

func TestUnlisted(t *testing.T) {
	r := newRegistry(testCfg)
	now := time.Unix(1000, 0)
	a, _, _ := r.heartbeat(netip.MustParseAddrPort("203.0.113.5:1"), heartbeat{Name: "g", Max: 6, Flags: flagUnlisted}, now)
	if len(r.list(now)) != 0 {
		t.Fatal("unlisted game in the list")
	}
	if _, ok := r.lookup(a.Code, now); !ok {
		t.Fatal("unlisted game not found by code")
	}
}

// A server whose router mapped another port (UPnP) is probed and listed at that port, its heartbeats' source port
// being the NAT's; a change of that port probes again and drops the reachability.
func TestPublicPort(t *testing.T) {
	r := newRegistry(testCfg)
	now := time.Unix(1000, 0)
	src := netip.MustParseAddrPort("203.0.113.5:51234")
	a, p, _ := r.heartbeat(src, heartbeat{Name: "g", Max: 6, PublicPort: 37641}, now)
	if p == nil || p.Addr.String() != "203.0.113.5:37641" {
		t.Fatalf("probe to %v", p)
	}
	r.probeReply(netip.MustParseAddrPort("203.0.113.5:37641"), p.Token, now)
	if e, _ := r.lookup(a.Code, now); !e.Reachable || e.Address != "203.0.113.5:37641" {
		t.Fatalf("listed %+v", e)
	}
	if _, p2, _ := r.heartbeat(src, heartbeat{Name: "g", Max: 6, PublicPort: 37641}, now.Add(time.Second)); p2 != nil {
		t.Fatal("probed again with the same public port")
	}
	_, p3, _ := r.heartbeat(src, heartbeat{Name: "g", Max: 6}, now.Add(2*time.Second))
	if p3 == nil || p3.Addr != src {
		t.Fatalf("no probe to the source port once the public port is gone: %v", p3)
	}
	if e, _ := r.lookup(a.Code, now.Add(2*time.Second)); e.Reachable || e.Code != a.Code {
		t.Fatalf("after the port changed %+v", e)
	}
}

// A server sends the code it had: after a coordinator restart (a fresh registry) it gets it back if nobody took it.
func TestCodeKept(t *testing.T) {
	r := newRegistry(testCfg)
	now := time.Unix(1000, 0)
	a, _, _ := r.heartbeat(netip.MustParseAddrPort("203.0.113.5:1"), heartbeat{Name: "g", Max: 6, Code: "K7Q2MX"}, now)
	if a.Code != "K7Q2MX" {
		t.Fatalf("code %s, want the server's", a.Code)
	}
	b, _, _ := r.heartbeat(netip.MustParseAddrPort("203.0.113.6:1"), heartbeat{Name: "h", Max: 6, Code: "K7Q2MX"}, now)
	if b.Code == "K7Q2MX" || !validCode(b.Code) {
		t.Fatalf("a taken code given again: %s", b.Code)
	}
	if again, _, _ := r.heartbeat(netip.MustParseAddrPort("203.0.113.5:1"), heartbeat{Name: "g", Max: 6, Code: "ABCDEF"}, now); again.Code != "K7Q2MX" {
		t.Fatalf("a listing's code changed to %s", again.Code)
	}
}

// A server whose heartbeats come from a new address (its NAT's mapping or public IP changed) keeps its code and token
// when it names both; the code alone doesn't move it.
func TestCodeMoves(t *testing.T) {
	r := newRegistry(testCfg)
	now := time.Unix(1000, 0)
	a, _, _ := r.heartbeat(netip.MustParseAddrPort("203.0.113.5:1"), heartbeat{Name: "g", Max: 6}, now)
	b, _, _ := r.heartbeat(netip.MustParseAddrPort("203.0.113.5:2"), heartbeat{Name: "g", Max: 6, Code: a.Code}, now)
	if b.Code == a.Code {
		t.Fatal("a code taken without its token")
	}
	c, p, err := r.heartbeat(netip.MustParseAddrPort("198.51.100.7:9"), heartbeat{Name: "g", Max: 6, Code: a.Code, Token: a.Token}, now)
	if err != nil || c.Code != a.Code || c.Token != a.Token || p == nil {
		t.Fatalf("moved: %v %+v %v", err, c, p)
	}
	if l := r.list(now); len(l) != 2 {
		t.Fatalf("the old address still listed: %+v", l)
	}
	if exp, _ := r.tick(now); len(exp) != 0 {
		t.Fatalf("a moved code expired: %v", exp)
	}
	// At the per-IP and total caps, a move from that IP still goes through
	if _, _, err := r.heartbeat(netip.MustParseAddrPort("203.0.113.5:4"), heartbeat{Name: "g", Max: 6}, now); err != nil {
		t.Fatal(err)
	}
	d, _, err := r.heartbeat(netip.MustParseAddrPort("203.0.113.5:3"), heartbeat{Name: "g", Max: 6, Code: b.Code, Token: b.Token}, now)
	if err != nil || d.Code != b.Code {
		t.Fatalf("move at the cap: %v %s", err, d.Code)
	}
}

// A goodbye with the listing's token removes it at once and its code comes out of the next tick; a wrong token or
// source does nothing.
func TestGoodbye(t *testing.T) {
	r := newRegistry(testCfg)
	now := time.Unix(1000, 0)
	addr := netip.MustParseAddrPort("203.0.113.5:1")
	a, _, _ := r.heartbeat(addr, heartbeat{Name: "g", Max: 6, Flags: 2 << flagModeShift}, now)
	if l := r.list(now); len(l) != 1 || l[0].Mode != "points" {
		t.Fatalf("listed %+v", l)
	}
	if r.goodbye(addr, [8]byte{}) || r.goodbye(netip.MustParseAddrPort("203.0.113.5:2"), a.Token) {
		t.Fatal("goodbye taken without the token or from another address")
	}
	if !r.goodbye(addr, a.Token) || len(r.list(now)) != 0 {
		t.Fatal("still listed after the goodbye")
	}
	if exp, _ := r.tick(now); len(exp) != 1 || exp[0] != a.Code {
		t.Fatalf("expired %v", exp)
	}
	if exp, _ := r.tick(now); len(exp) != 0 {
		t.Fatalf("expired again %v", exp)
	}
	if _, _, err := r.heartbeat(addr, heartbeat{Name: "g", Max: 6}, now); err != nil {
		t.Fatal("per-IP count not given back")
	}
}
