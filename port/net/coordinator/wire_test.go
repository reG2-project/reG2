package main

import (
	"encoding/binary"
	"net/netip"
	"reflect"
	"testing"
)

// The encoders and parsers of what the game sends or reads: the coordinator itself never needs them.

func (hb heartbeat) encode() []byte {
	b := append(magic[:], msgHeartbeat, wireVersion)
	b = binary.LittleEndian.AppendUint32(b, hb.Nonce)
	b = binary.LittleEndian.AppendUint16(b, hb.PublicPort)
	b = append(b, byte(hb.Players), byte(hb.Max), hb.Flags)
	for _, s := range []string{hb.Name, hb.Map, hb.Build} {
		b = append(b, byte(len(s)))
		b = append(b, s...)
	}
	b = append(b, hb.Cookie[:]...)
	b = append(b, byte(len(hb.LAN)))
	for _, a := range hb.LAN {
		b = encodeAddr4(b, a)
	}
	if hb.Code != "" {
		b = append(append(b, hb.Code...), hb.Proof[:]...)
	}
	return b
}

func parseAck(b []byte) (ack, error) {
	var a ack
	if packetType(b) != msgAck || len(b) < ackSize {
		return a, errBadPacket
	}
	a.Nonce = binary.LittleEndian.Uint32(b[5:])
	a.Code = string(b[9:15])
	a.Reachable = b[15]&flagReachable != 0
	a.Interval = b[16]
	copy(a.Token[:], b[17:25])
	copy(a.Proof[:], b[25:33])
	return a, nil
}

func parseCookie(b []byte) (nonce uint32, cookie [8]byte, err error) {
	if packetType(b) != msgCookie || len(b) < cookieSize {
		return 0, cookie, errBadPacket
	}
	return binary.LittleEndian.Uint32(b[5:]), [8]byte(b[9:17]), nil
}

func encodeGoodbye(token [8]byte) []byte {
	return append(append(magic[:], msgGoodbye), token[:]...)
}

func (p punchAsk) encode() []byte {
	b := append(magic[:], msgPunchAsk, wireVersion)
	b = binary.LittleEndian.AppendUint32(b, p.Nonce)
	b = append(b, p.Code...)
	b = append(b, p.Cookie[:]...)
	b = append(b, byte(len(p.LAN)))
	for _, a := range p.LAN {
		b = encodeAddr4(b, a)
	}
	return append(b, make([]byte, punchAskSize-len(b))...)
}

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
	blank := hb
	blank.Name = "   "
	if _, err := parseHeartbeat(blank.encode()); err == nil {
		t.Fatal("blank name accepted")
	}
	big := hb
	big.Name, big.Players, big.Max = "  padded ", 250, 255
	if got, _ := parseHeartbeat(big.encode()); got.Name != "padded" || got.Max != maxPlayers || got.Players != maxPlayers {
		t.Fatalf("name or players not clamped: %q %d/%d", got.Name, got.Players, got.Max)
	}
}

func TestAckAndProbe(t *testing.T) {
	a := ack{Nonce: 9, Code: "K7Q2MX", Reachable: true, Interval: 10, Token: [8]byte{1, 2, 3, 4, 5, 6, 7, 8}, Proof: [8]byte{9, 8, 7}}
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

func TestLANPrivateOnly(t *testing.T) {
	hb := heartbeat{Nonce: 7, Max: 6, Name: "g", Map: "m", Build: "b", LAN: []netip.AddrPort{
		netip.MustParseAddrPort("192.168.1.20:1"), netip.MustParseAddrPort("8.8.8.8:2"), netip.MustParseAddrPort("100.64.3.4:3"),
		netip.MustParseAddrPort("127.0.0.1:4")}}
	got, err := parseHeartbeat(hb.encode())
	want := []netip.AddrPort{netip.MustParseAddrPort("192.168.1.20:1"), netip.MustParseAddrPort("100.64.3.4:3")}
	if err != nil || !reflect.DeepEqual(got.LAN, want) {
		t.Fatalf("%v %v", err, got.LAN)
	}
	for _, a := range []string{"10.0.0.1", "172.16.0.1", "172.31.255.255", "169.254.1.1", "100.127.255.255"} {
		if !privateLAN(netip.MustParseAddr(a)) {
			t.Errorf("%s refused", a)
		}
	}
	for _, a := range []string{"172.32.0.1", "100.128.0.1", "100.63.255.255", "203.0.113.5", "0.0.0.0", "255.255.255.255"} {
		if privateLAN(netip.MustParseAddr(a)) {
			t.Errorf("%s taken", a)
		}
	}
}

func TestHeartbeatCode(t *testing.T) {
	hb := heartbeat{Nonce: 7, Max: 6, Name: "g", Map: "m", Build: "b", LAN: []netip.AddrPort{netip.MustParseAddrPort("192.168.1.20:27920")},
		Code: "K7Q2MX", Proof: [8]byte{1, 2, 3, 4, 5, 6, 7, 8}}
	if got, err := parseHeartbeat(append(hb.encode(), 0, 0)); err != nil || !reflect.DeepEqual(got, hb) {
		t.Fatalf("%v %+v", err, got)
	}
	hb.LAN = nil
	if got, _ := parseHeartbeat(hb.encode()); got.Code != "K7Q2MX" {
		t.Fatalf("code without LAN addresses: %+v", got)
	}
	if got, _ := parseHeartbeat(hb.encode()[:len(hb.encode())-1]); got.Code != "" {
		t.Fatalf("code without a whole proof kept: %q", got.Code)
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
