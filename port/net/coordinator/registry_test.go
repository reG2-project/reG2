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

// A server sends the code it had with the ack's proof: after a coordinator restart (a fresh registry with the same
// key) it gets it back. Without the proof, nobody gets a code they name.
func TestCodeKept(t *testing.T) {
	cfg := testCfg
	cfg.CodeKey[0] = 1
	r := newRegistry(cfg)
	now := time.Unix(1000, 0)
	a, _, _ := r.heartbeat(netip.MustParseAddrPort("203.0.113.5:1"), heartbeat{Name: "g", Max: 6}, now)
	r = newRegistry(cfg)
	if b, _, _ := r.heartbeat(netip.MustParseAddrPort("203.0.113.6:1"), heartbeat{Name: "h", Max: 6, Code: a.Code}, now); b.Code == a.Code {
		t.Fatal("a code taken without its proof")
	}
	if b, _, _ := r.heartbeat(netip.MustParseAddrPort("203.0.113.6:2"), heartbeat{Name: "h", Max: 6, Code: a.Code, Proof: [8]byte{1}}, now); b.Code == a.Code {
		t.Fatal("a code taken with a wrong proof")
	}
	if b, _, _ := r.heartbeat(netip.MustParseAddrPort("203.0.113.5:1"), heartbeat{Name: "g", Max: 6, Code: a.Code, Proof: a.Proof}, now); b.Code != a.Code {
		t.Fatalf("code %s, want the server's %s", b.Code, a.Code)
	}
	if newRegistry(testCfg).codeProof(a.Code) == a.Proof {
		t.Fatal("another key's proof matches")
	}
	other, _, _ := r.heartbeat(netip.MustParseAddrPort("203.0.113.7:1"), heartbeat{Name: "i", Max: 6}, now)
	if again, _, _ := r.heartbeat(netip.MustParseAddrPort("203.0.113.5:1"), heartbeat{Name: "g", Max: 6, Code: other.Code, Proof: other.Proof}, now); again.Code != a.Code {
		t.Fatalf("a listing's code changed to %s", again.Code)
	}
}

// A heartbeat from a new address (NAT rebinding, a new public IP) with the code and its proof takes the listing over,
// with its token; the old address's listing is gone and its IP's count given back.
func TestListingTakeover(t *testing.T) {
	r := newRegistry(testCfg)
	now := time.Unix(1000, 0)
	old, moved := netip.MustParseAddrPort("203.0.113.5:1"), netip.MustParseAddrPort("198.51.100.9:7")
	a, _, _ := r.heartbeat(old, heartbeat{Name: "g", Max: 6}, now)
	b, p, err := r.heartbeat(moved, heartbeat{Name: "g", Max: 6, Code: a.Code, Proof: a.Proof}, now)
	if err != nil || b.Code != a.Code || b.Token != a.Token || p == nil || p.Addr != moved {
		t.Fatalf("takeover: %v %+v %+v", err, b, p)
	}
	if len(r.byAddr) != 1 || r.byAddr[old] != nil || r.perIP[old.Addr()] != 0 || r.perIP[moved.Addr()] != 1 {
		t.Fatal("the old address still holds the listing")
	}
	if host, _, _ := r.hostAddr(a.Code); host != moved {
		t.Fatalf("punches go to %v", host)
	}
	if c, _, _ := r.heartbeat(old, heartbeat{Name: "x", Max: 6, Code: a.Code}, now); c.Code == a.Code {
		t.Fatal("the old address took the code back without the proof")
	}
}

// A goodbye with the listing's token removes it at once; a wrong token or source does nothing.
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
	if _, _, err := r.heartbeat(addr, heartbeat{Name: "g", Max: 6}, now); err != nil {
		t.Fatal("per-IP count not given back")
	}
}
