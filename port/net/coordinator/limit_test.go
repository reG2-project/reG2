package main

import (
	"net/netip"
	"testing"
	"time"
)

func TestIPLimiter(t *testing.T) {
	l := newIPLimiter(1, 3, 2)
	now := time.Unix(1000, 0)
	a, b, c := netip.MustParseAddr("192.0.2.1"), netip.MustParseAddr("192.0.2.2"), netip.MustParseAddr("192.0.2.3")
	for i := 0; i < 3; i++ {
		if !l.allow(a, now) {
			t.Fatal("burst refused")
		}
	}
	if l.allow(a, now) {
		t.Fatal("past the burst allowed")
	}
	if !l.allow(a, now.Add(time.Second)) {
		t.Fatal("not refilled")
	}
	if !l.allow(netip.MustParseAddr("::ffff:192.0.2.2"), now) || !l.allow(b, now) {
		t.Fatal("second IP refused")
	}
	if !l.allow(c, now) || len(l.m) != 2 {
		t.Fatal("IP past the tracked cap refused, or the cap not kept")
	}
	l.sweep(now.Add(time.Minute))
	if len(l.m) != 0 {
		t.Fatal("sweep kept full buckets")
	}
}

// A flood from more spoofed or IPv6 sources than the limiter tracks must not lock out a new real client, and the
// addresses of one IPv6 /64 share a bucket.
func TestIPLimiterFlood(t *testing.T) {
	l := newIPLimiter(10, 20, 1000)
	now := time.Unix(1000, 0)
	for i := 0; i < 5000; i++ {
		l.allow(netip.AddrFrom4([4]byte{10, byte(i >> 16), byte(i >> 8), byte(i)}), now)
	}
	if len(l.m) > 1000 {
		t.Fatalf("%d IPs tracked", len(l.m))
	}
	if !l.allow(netip.MustParseAddr("192.0.2.1"), now) {
		t.Fatal("new client refused after a flood")
	}
	allowed := 0
	for i := 0; i < 100; i++ {
		ip := netip.AddrFrom16([16]byte{0x20, 0x01, 0x0d, 0xb8, 15: byte(i)})
		if l.allow(ip, now) {
			allowed++
		}
	}
	if allowed != 20 {
		t.Fatalf("one /64 got %d packets, want its burst of 20", allowed)
	}
}

func TestIPKey(t *testing.T) {
	for in, want := range map[string]string{
		"192.0.2.1":            "192.0.2.1",
		"::ffff:192.0.2.1":     "192.0.2.1",
		"2001:db8:1:2:3:4:5:6": "2001:db8:1:2::",
		"fe80::1%eth0":         "fe80::",
	} {
		if got := ipKey(netip.MustParseAddr(in)); got.String() != want {
			t.Errorf("ipKey(%s) = %s, want %s", in, got, want)
		}
	}
}

func TestConnCounter(t *testing.T) {
	c := newConnCounter(2, 3)
	ip := netip.MustParseAddr("192.0.2.1")
	if !c.acquire(ip) || !c.acquire(ip) || c.acquire(ip) {
		t.Fatal("cap not applied")
	}
	c.release(ip)
	if !c.acquire(ip) {
		t.Fatal("release didn't free a slot")
	}
	v6 := newConnCounter(1, 3)
	if !v6.acquire(netip.MustParseAddr("2001:db8::1")) || v6.acquire(netip.MustParseAddr("2001:db8::2")) {
		t.Fatal("one IPv6 /64 not counted as one IP")
	}
	if !v6.acquire(netip.MustParseAddr("2001:db8:0:1::1")) || !v6.acquire(netip.MustParseAddr("2001:db8:0:2::1")) ||
		v6.acquire(netip.MustParseAddr("2001:db8:0:3::1")) {
		t.Fatal("one IPv6 /48's /64s not capped together")
	}
	v6.release(netip.MustParseAddr("2001:db8::1"))
	if !v6.acquire(netip.MustParseAddr("2001:db8:0:3::1")) || len(v6.m) != 4 {
		t.Fatalf("release didn't free the /48's slot: %v", v6.m)
	}
}
