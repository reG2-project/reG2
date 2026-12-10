package main

import (
	"net/netip"
	"testing"
	"time"
)

var testCfg = registryConfig{TTL: 35 * time.Second, ProbeInterval: 30 * time.Second, MaxPerIP: 2, MaxListings: 3}

// reachableNow answers a listing's probe, so it is listed.
func reachableNow(t *testing.T, r *registry, p *probe, now time.Time) {
	t.Helper()
	if p == nil || !r.probeReply(p.Addr, p.Token, now) {
		t.Fatal("probe reply refused")
	}
}

func TestListingExpiry(t *testing.T) {
	r := newRegistry(testCfg)
	now := time.Unix(1000, 0)
	addr := netip.MustParseAddrPort("203.0.113.5:27920")
	a, p, err := r.heartbeat(addr, heartbeat{Name: "game", Max: 6}, now)
	if err != nil || p == nil || a.Public != addr || a.Reachable || a.Listed {
		t.Fatalf("first heartbeat: %v %v %+v", err, p, a)
	}
	reachableNow(t, r, p, now)
	a2, p2, _ := r.heartbeat(addr, heartbeat{Name: "game", Players: 2, Max: 6}, now.Add(20*time.Second))
	if a2.Token != a.Token || p2 != nil || !a2.Reachable || !a2.Listed {
		t.Fatalf("a refresh must keep the token, not probe again, and tell it is listed: %+v", a2)
	}
	if exp, _ := r.tick(now.Add(50 * time.Second)); len(exp) != 0 {
		t.Fatal("expired while heartbeats continue")
	}
	if l := r.list(now.Add(20 * time.Second)); len(l) != 1 || l[0].Players != 2 {
		t.Fatalf("list %+v", l)
	}
	exp, _ := r.tick(now.Add(55 * time.Second))
	if len(exp) != 1 || exp[0] != addr {
		t.Fatalf("expired %v", exp)
	}
	if len(r.list(now)) != 0 || len(r.perIP) != 0 || len(r.byProbe) != 0 || len(r.byAddr) != 0 {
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

// Only a probe's reply from the server's IP makes it reachable, and only reachable games are listed.
func TestReachability(t *testing.T) {
	r := newRegistry(testCfg)
	now := time.Unix(1000, 0)
	addr := netip.MustParseAddrPort("203.0.113.5:27920")
	_, p, _ := r.heartbeat(addr, heartbeat{Name: "g", Max: 6}, now)
	if r.probeReply(netip.MustParseAddrPort("198.51.100.9:27920"), p.Token, now) {
		t.Fatal("reply from another IP accepted")
	}
	if r.probeReply(addr, [8]byte{1}, now) {
		t.Fatal("reply with a wrong token accepted")
	}
	if len(r.list(now)) != 0 {
		t.Fatal("listed before any reply")
	}
	if !r.probeReply(netip.MustParseAddrPort("203.0.113.5:40000"), p.Token, now) {
		t.Fatal("reply from the server's IP refused")
	}
	if l := r.list(now); len(l) != 1 || l[0].Address != "203.0.113.5:27920" {
		t.Fatalf("not listed after a reply: %+v", l)
	}
	// Heartbeats continue, probes go unanswered: reachable until two probes are missed.
	var a ack
	for s := 10; s <= 70; s += 10 {
		a, _, _ = r.heartbeat(addr, heartbeat{Name: "g", Max: 6}, now.Add(time.Duration(s)*time.Second))
		r.tick(now.Add(time.Duration(s) * time.Second))
	}
	if a.Reachable || a.Listed || len(r.list(now.Add(70*time.Second))) != 0 {
		t.Fatal("still reachable after missed probes")
	}
}

// A private game is probed and told whether it is reachable, but never listed.
func TestPrivate(t *testing.T) {
	r := newRegistry(testCfg)
	now := time.Unix(1000, 0)
	_, p, _ := r.heartbeat(netip.MustParseAddrPort("203.0.113.5:1"), heartbeat{Name: "g", Max: 6, Flags: flagPrivate}, now)
	reachableNow(t, r, p, now)
	a, _, _ := r.heartbeat(netip.MustParseAddrPort("203.0.113.5:1"), heartbeat{Name: "g", Max: 6, Flags: flagPrivate}, now)
	if !a.Reachable || a.Listed || len(r.list(now)) != 0 {
		t.Fatalf("private game: %+v, list %v", a, r.list(now))
	}
}

func TestPasswordFlag(t *testing.T) {
	r := newRegistry(testCfg)
	now := time.Unix(1000, 0)
	_, p, _ := r.heartbeat(netip.MustParseAddrPort("203.0.113.5:1"), heartbeat{Name: "g", Max: 6, Flags: flagPassword | 3<<flagModeShift}, now)
	reachableNow(t, r, p, now)
	if l := r.list(now); len(l) != 1 || !l[0].Password || l[0].Mode != "tag" {
		t.Fatalf("list %+v", l)
	}
}

// A server whose router mapped another port (UPnP) is probed and listed at that port, its heartbeats' source port
// being the NAT's; a change of that port probes again and drops the reachability.
func TestPublicPort(t *testing.T) {
	r := newRegistry(testCfg)
	now := time.Unix(1000, 0)
	src := netip.MustParseAddrPort("203.0.113.5:51234")
	a, p, _ := r.heartbeat(src, heartbeat{Name: "g", Max: 6, PublicPort: 37641}, now)
	if p == nil || p.Addr.String() != "203.0.113.5:37641" || a.Public != p.Addr {
		t.Fatalf("probe to %v, ack %+v", p, a)
	}
	r.probeReply(netip.MustParseAddrPort("203.0.113.5:37641"), p.Token, now)
	if l := r.list(now); len(l) != 1 || l[0].Address != "203.0.113.5:37641" {
		t.Fatalf("listed %+v", l)
	}
	if _, p2, _ := r.heartbeat(src, heartbeat{Name: "g", Max: 6, PublicPort: 37641}, now.Add(time.Second)); p2 != nil {
		t.Fatal("probed again with the same public port")
	}
	a3, p3, _ := r.heartbeat(src, heartbeat{Name: "g", Max: 6}, now.Add(2*time.Second))
	if p3 == nil || p3.Addr != src || a3.Reachable || a3.Public != src {
		t.Fatalf("no probe to the source port once the public port is gone: %v %+v", p3, a3)
	}
}

// A goodbye with the listing's token removes it at once; a wrong token or source does nothing.
func TestGoodbye(t *testing.T) {
	r := newRegistry(testCfg)
	now := time.Unix(1000, 0)
	addr := netip.MustParseAddrPort("203.0.113.5:1")
	a, p, _ := r.heartbeat(addr, heartbeat{Name: "g", Max: 6, Flags: 2 << flagModeShift}, now)
	reachableNow(t, r, p, now)
	if l := r.list(now); len(l) != 1 || l[0].Mode != "points" {
		t.Fatalf("listed %+v", l)
	}
	if r.goodbye(addr, [8]byte{}) || r.goodbye(netip.MustParseAddrPort("203.0.113.5:2"), a.Token) {
		t.Fatal("goodbye taken without the token or from another address")
	}
	if !r.goodbye(addr, a.Token) || len(r.list(now)) != 0 {
		t.Fatal("still listed after the goodbye")
	}
	if _, _, err := r.heartbeat(addr, heartbeat{Name: "g", Max: 6}, now); err != nil {
		t.Fatal("per-IP count not given back")
	}
}
