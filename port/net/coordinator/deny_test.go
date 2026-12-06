package main

import (
	"net/netip"
	"os"
	"path/filepath"
	"testing"
	"time"
)

// A deny list's prefixes and words refuse new listings and drop the ones already there.
func TestDeny(t *testing.T) {
	path := filepath.Join(t.TempDir(), "deny")
	os.WriteFile(path, []byte("# comment\n\n203.0.113.0/24\n2001:db8::1\nBadWord\n"), 0o600)
	d, err := loadDeny(path)
	if err != nil || len(d.prefixes) != 2 || len(d.words) != 1 {
		t.Fatalf("%v %+v", err, d)
	}
	r := newRegistry(registryConfig{TTL: time.Minute, ProbeInterval: time.Minute, MaxPerIP: 4, MaxListings: 10})
	now := time.Now()
	kept := netip.MustParseAddrPort("198.51.100.1:1")
	if _, _, err := r.heartbeat(kept, heartbeat{Name: "fine"}, now); err != nil {
		t.Fatal(err)
	}
	if _, _, err := r.heartbeat(netip.MustParseAddrPort("198.51.100.2:1"), heartbeat{Name: "a badword game"}, now); err != nil {
		t.Fatal(err)
	}
	r.setDeny(d)
	if len(r.byAddr) != 1 || r.byAddr[kept] == nil {
		t.Fatalf("listings after the deny list: %d", len(r.byAddr))
	}
	for _, a := range []string{"203.0.113.9:1", "[2001:db8::1]:1", "[::ffff:203.0.113.9]:1"} {
		if _, _, err := r.heartbeat(netip.MustParseAddrPort(a), heartbeat{Name: "fine"}, now); err != errDenied {
			t.Fatalf("%s: %v", a, err)
		}
	}
	if _, _, err := r.heartbeat(kept, heartbeat{Name: "now BADWORD"}, now); err != errDenied || len(r.byAddr) != 0 {
		t.Fatalf("renamed to a denied name: %v, %d listings", err, len(r.byAddr))
	}
}
