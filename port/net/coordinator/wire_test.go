package main

import (
	"net/netip"
	"reflect"
	"testing"
)

func TestHeartbeatRoundTrip(t *testing.T) {
	hb := heartbeat{Nonce: 7, PublicPort: 27920, Players: 3, Max: 6, Flags: flagUnlisted, Name: "Sunday game", Map: "downtown-6p", Build: "v0.9.0-abc1234",
		Cookie: [8]byte{1, 2, 3, 4, 5, 6, 7, 8}, LAN: []netip.AddrPort{netip.MustParseAddrPort("192.168.1.20:27920")}}
	got, err := parseHeartbeat(append(hb.encode(), 0, 0))
	if err != nil || !reflect.DeepEqual(got, hb) {
		t.Fatalf("%v %+v", err, got)
	}
	b := hb.encode()
	if got, err := parseHeartbeat(b[:len(b)-7]); err != nil || got.Cookie != hb.Cookie || got.LAN != nil {
		t.Fatalf("heartbeat without LAN addresses: %v %+v", err, got)
	}
	if _, err := parseHeartbeat(b[:len(b)-8]); err == nil {
		t.Fatal("heartbeat without a whole cookie accepted")
	}
	later := append([]byte(nil), b...)
	later[5] = wireVersion + 1
	if got, err := parseHeartbeat(append(later, 1, 2, 3)); err != nil || got.Name != hb.Name {
		t.Fatalf("a later version's heartbeat: %v %+v", err, got)
	}
	later[5] = 0
	if _, err := parseHeartbeat(later); err == nil {
		t.Fatal("version 0 accepted")
	}
	long := hb
	long.Name = "0123456789012345678901234567890123"
	if _, err := parseHeartbeat(long.encode()); err == nil {
		t.Fatal("name past 32 bytes accepted")
	}
	odd := hb
	odd.Name = "a\x1bb\xffc"
	if got, _ := parseHeartbeat(odd.encode()); got.Name != "a?b?c" {
		t.Fatalf("unprintable bytes kept: %q", got.Name)
	}
}

func TestAckAndProbe(t *testing.T) {
	a := ack{Nonce: 9, Code: "K7Q2MX", Reachable: true, Interval: 10, Token: [8]byte{1, 2, 3, 4, 5, 6, 7, 8}}
	b := a.encode()
	if len(b) != ackSize {
		t.Fatalf("ack is %d bytes, want %d", len(b), ackSize)
	}
	if got, err := parseAck(b); err != nil || got != a {
		t.Fatalf("%v %+v", err, got)
	}
	p := encodeProbe(msgProbe, a.Token)
	if len(p) != probeSize {
		t.Fatal("probe size")
	}
	p[4] = msgProbeReply
	if tok, err := parseProbe(p, msgProbeReply); err != nil || tok != a.Token {
		t.Fatal("probe reply")
	}
}

func TestCookieMessage(t *testing.T) {
	b := encodeCookie(9, [8]byte{1, 2, 3, 4, 5, 6, 7, 8})
	if len(b) != cookieSize || cookieSize > ackSize {
		t.Fatalf("cookie message is %d bytes", len(b))
	}
	if n, c, err := parseCookie(b); err != nil || n != 9 || c != [8]byte{1, 2, 3, 4, 5, 6, 7, 8} {
		t.Fatal("cookie round trip")
	}
}

func TestPunchAskLAN(t *testing.T) {
	p := punchAsk{Nonce: 3, Code: "ABCDEF", Cookie: [8]byte{1}, LAN: []netip.AddrPort{netip.MustParseAddrPort("10.0.0.5:4000")}}
	b := p.encode()
	if len(b) != punchAskSize {
		t.Fatalf("%d bytes", len(b))
	}
	if got, err := parsePunchAsk(b); err != nil || !reflect.DeepEqual(got, p) {
		t.Fatalf("%v %+v", err, got)
	}
	b[24] = punchAskLAN + 1
	if got, _ := parsePunchAsk(b); got.LAN != nil {
		t.Fatalf("too many LAN addresses kept: %v", got.LAN)
	}
	copy(b[10:], "abcdef")
	if got, _ := parsePunchAsk(b); got.Code != "ABCDEF" {
		t.Fatalf("lowercase code not uppercased: %q", got.Code)
	}
}

func TestHeartbeatCode(t *testing.T) {
	hb := heartbeat{Nonce: 7, Max: 6, Name: "g", Map: "m", Build: "b", LAN: []netip.AddrPort{netip.MustParseAddrPort("192.168.1.20:27920")},
		Code: "K7Q2MX"}
	if got, err := parseHeartbeat(append(hb.encode(), 0, 0)); err != nil || !reflect.DeepEqual(got, hb) {
		t.Fatalf("%v %+v", err, got)
	}
	hb.LAN = nil
	if got, _ := parseHeartbeat(hb.encode()); got.Code != "K7Q2MX" {
		t.Fatalf("code without LAN addresses: %+v", got)
	}
	hb.Code = "K7Q2M0"
	if got, _ := parseHeartbeat(hb.encode()); got.Code != "" {
		t.Fatalf("invalid code kept: %q", got.Code)
	}
	if token, err := parseGoodbye(encodeGoodbye([8]byte{1, 2, 3, 4, 5, 6, 7, 8})); err != nil || token != [8]byte{1, 2, 3, 4, 5, 6, 7, 8} {
		t.Fatalf("goodbye %v %v", err, token)
	}
	if _, err := parseGoodbye(encodeGoodbye([8]byte{})[:12]); err == nil {
		t.Fatal("short goodbye accepted")
	}
}
