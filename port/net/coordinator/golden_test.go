package main

import (
	"encoding/hex"
	"flag"
	"fmt"
	"net/netip"
	"os"
	"strings"
	"testing"
)

var update = flag.Bool("update", false, "write the golden vectors again")

const goldenFile = "../testdata/coordinator_wire.txt"

// The fixed inputs of the golden vectors, the same in tests/test_coordinator.cpp.
var (
	gCookie = [8]byte{11, 12, 13, 14, 15, 16, 17, 18}
	gToken  = [8]byte{31, 32, 33, 34, 35, 36, 37, 38}
	gHB     = heartbeat{Nonce: 0x04030201, PublicPort: 27920, Players: 3, Max: 6, Flags: flagPassword | flagPrivate | 1<<flagModeShift,
		Name: "Sunday game", Map: "downtown-6p", Build: "v0.9.0-abc1234", Cookie: gCookie}
	gAck = ack{Nonce: 0x04030201, Reachable: true, Listed: false, Interval: 10, Token: gToken, Public: netip.MustParseAddrPort("203.0.113.5:27920")}
)

func readGolden(t *testing.T) map[string][]byte {
	b, err := os.ReadFile(goldenFile)
	if err != nil {
		t.Fatal(err)
	}
	out := map[string][]byte{}
	for _, line := range strings.Split(string(b), "\n") {
		if f := strings.Fields(line); len(f) == 2 && !strings.HasPrefix(line, "#") {
			if out[f[0]], err = hex.DecodeString(f[1]); err != nil {
				t.Fatal(err)
			}
		}
	}
	return out
}

// The messages the coordinator and the game exchange, from fixed inputs: what Go builds is what the game reads, and
// the other way round (tests/test_coordinator.cpp checks the same file). Info is between games only: the C++ test's.
func TestGolden(t *testing.T) {
	built := []struct {
		name string
		b    []byte
	}{
		{"heartbeat", gHB.encode()},
		{"ack", gAck.encode()},
		{"cookie", encodeCookie(0x04030201, gCookie)},
	}
	if *update {
		g := readGolden(t)
		var s strings.Builder
		s.WriteString("# The coordinator's UDP messages (port/net/coordinator/README.md) from the fixed inputs of the coordinator's\n")
		s.WriteString("# golden_test.go and tests/test_coordinator.cpp, which both check them. go test -run Golden -update writes them.\n")
		for _, m := range built {
			fmt.Fprintf(&s, "%s %x\n", m.name, m.b)
		}
		fmt.Fprintf(&s, "info %x\n", g["info"])
		if err := os.WriteFile(goldenFile, []byte(s.String()), 0o644); err != nil {
			t.Fatal(err)
		}
	}
	g := readGolden(t)
	for _, m := range built {
		if string(g[m.name]) != string(m.b) {
			t.Errorf("%s: built %x, golden %x", m.name, m.b, g[m.name])
		}
	}
	if hb, err := parseHeartbeat(g["heartbeat"]); err != nil || hb != gHB {
		t.Errorf("heartbeat read %v %+v", err, hb)
	}
	if a, err := parseAck(g["ack"]); err != nil || a != gAck {
		t.Errorf("ack read %v %+v", err, a)
	}
	if len(g["info"]) == 0 {
		t.Error("no info vector")
	}
}
