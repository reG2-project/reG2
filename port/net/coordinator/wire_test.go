package main

import (
	"encoding/binary"
	"net/netip"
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
	return append(b, hb.Cookie[:]...)
}

func parseAck(b []byte) (ack, error) {
	var a ack
	if packetType(b) != msgAck || len(b) < ackSize {
		return a, errBadPacket
	}
	a.Nonce = binary.LittleEndian.Uint32(b[5:])
	a.Reachable = b[9]&ackReachable != 0
	a.Listed = b[9]&ackListed != 0
	a.Interval = b[10]
	copy(a.Token[:], b[11:19])
	a.Public = netip.AddrPortFrom(netip.AddrFrom4([4]byte(b[19:23])), binary.LittleEndian.Uint16(b[23:]))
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

func TestHeartbeatRoundTrip(t *testing.T) {
	hb := heartbeat{Nonce: 7, PublicPort: 27920, Players: 3, Max: 6, Flags: flagPrivate | flagPassword, Name: "Sunday game", Map: "downtown-6p",
		Build: "v0.9.0-abc1234", Cookie: [8]byte{1, 2, 3, 4, 5, 6, 7, 8}}
	got, err := parseHeartbeat(append(hb.encode(), 0, 0))
	if err != nil || got != hb {
		t.Fatalf("%v %+v", err, got)
	}
	b := hb.encode()
	if _, err := parseHeartbeat(b[:len(b)-1]); err == nil {
		t.Fatal("heartbeat without a whole cookie accepted")
	}
	later := append([]byte(nil), b...)
	later[5] = wireVersion + 1
	if got, err := parseHeartbeat(append(later, 1, 2, 3)); err != nil || got.Name != hb.Name {
		t.Fatalf("a later version's heartbeat: %v %+v", err, got)
	}
	later[5] = wireVersion - 1
	if _, err := parseHeartbeat(later); err == nil {
		t.Fatal("version 1 accepted")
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
	a := ack{Nonce: 9, Reachable: true, Listed: true, Interval: 10, Token: [8]byte{1, 2, 3, 4, 5, 6, 7, 8},
		Public: netip.MustParseAddrPort("203.0.113.5:27920")}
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

func TestGoodbyeMessage(t *testing.T) {
	if token, err := parseGoodbye(encodeGoodbye([8]byte{1, 2, 3, 4, 5, 6, 7, 8})); err != nil || token != [8]byte{1, 2, 3, 4, 5, 6, 7, 8} {
		t.Fatalf("goodbye %v %v", err, token)
	}
	if _, err := parseGoodbye(encodeGoodbye([8]byte{})[:12]); err == nil {
		t.Fatal("short goodbye accepted")
	}
}
