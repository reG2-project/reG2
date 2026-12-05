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
	if l.allow(c, now) {
		t.Fatal("IP past the tracked cap allowed")
	}
	l.sweep(now.Add(time.Minute))
	if !l.allow(c, now.Add(time.Minute)) {
		t.Fatal("sweep didn't free room")
	}
}

func TestConnCounter(t *testing.T) {
	c := &connCounter{max: 2, m: map[netip.Addr]int{}}
	ip := netip.MustParseAddr("192.0.2.1")
	if !c.acquire(ip) || !c.acquire(ip) || c.acquire(ip) {
		t.Fatal("cap not applied")
	}
	c.release(ip)
	if !c.acquire(ip) {
		t.Fatal("release didn't free a slot")
	}
}
