package main

import (
	"encoding/binary"
	"errors"
	"net/netip"
	"strings"
)

// Every coordinator datagram starts with this magic, then a type byte. ENet would read peer id 0xF52
// from it, beyond any peer count the game uses, so the game's intercept callback can claim it.
var magic = [4]byte{0xFF, 'R', 'G', '2'}

const (
	msgHeartbeat  = 1
	msgAck        = 2
	msgProbe      = 3
	msgProbeReply = 4
	msgCookie     = 12
	msgPunchAsk   = 7
	msgPunchReply = 8
	msgPunchTo    = 9
	msgPunchDone  = 11
	msgGoodbye    = 13

	wireVersion = 1

	flagPassword  = 1 << 0
	flagUnlisted  = 1 << 1
	flagModeShift = 2 // bits 2-3: the game type, 1 frags, 2 points, 3 tag, 0 unknown
	flagReachable = 1 << 0

	maxName  = 32
	maxMap   = 20
	maxBuild = 40

	ackSize     = 5 + 4 + 6 + 1 + 1 + 8
	probeSize   = 5 + 8
	cookieSize  = 5 + 4 + 8
	goodbyeSize = 5 + 8

	punchAskSize   = 48
	punchReplySize = 5 + 4 + 1 + 6
	punchDoneSize  = 5 + 6 + 1

	punchOK      = 0
	punchNoCode  = 1
	punchNotIPv4 = 2

	maxLAN      = 4
	punchAskLAN = 3 // what fits in a punch request after its cookie
)

type heartbeat struct {
	Nonce      uint32
	PublicPort uint16 // the port players join at (a router's mapping), 0: the heartbeat's source port
	Players    int
	Max        int
	Flags      byte
	Name       string
	Map        string
	Build      string
	Cookie     [8]byte          // the last cookie message's, zeros before the first
	LAN        []netip.AddrPort // the server's addresses on its LAN, for players behind the same router
	Code       string           // the code it had, kept across a coordinator restart if free; "" for none
	Token      [8]byte          // after the code: the acks' token, which moves the code to a new address; zeros for none
}

type ack struct {
	Nonce     uint32
	Code      string
	Reachable bool
	Interval  byte
	Token     [8]byte
}

var errBadPacket = errors.New("bad packet")

func packetType(b []byte) int {
	if len(b) < 5 || [4]byte(b[:4]) != magic {
		return 0
	}
	return int(b[4])
}

func parseHeartbeat(b []byte) (heartbeat, error) {
	var hb heartbeat
	if packetType(b) != msgHeartbeat || len(b) < 5+1+4+2+3+3 || b[5] != wireVersion {
		return hb, errBadPacket
	}
	hb.Nonce = binary.LittleEndian.Uint32(b[6:])
	hb.PublicPort = binary.LittleEndian.Uint16(b[10:])
	hb.Players, hb.Max, hb.Flags = int(b[12]), int(b[13]), b[14]
	rest := b[15:]
	var err error
	if hb.Name, rest, err = readString(rest, maxName); err != nil {
		return hb, err
	}
	if hb.Map, rest, err = readString(rest, maxMap); err != nil {
		return hb, err
	}
	if hb.Build, rest, err = readString(rest, maxBuild); err != nil {
		return hb, err
	}
	if len(rest) >= len(hb.Cookie) {
		hb.Cookie = [8]byte(rest)
		rest = rest[len(hb.Cookie):]
	}
	hb.LAN = parseLAN(rest, maxLAN)
	if len(rest) > 0 {
		if at := 1 + 6*int(rest[0]); len(rest) >= at+codeLen && validCode(string(rest[at:at+codeLen])) {
			hb.Code = string(rest[at : at+codeLen])
			if len(rest) >= at+codeLen+len(hb.Token) {
				hb.Token = [8]byte(rest[at+codeLen:])
			}
		}
	}
	if hb.Players > hb.Max {
		hb.Players = hb.Max
	}
	return hb, nil
}

func readString(b []byte, max int) (string, []byte, error) {
	if len(b) < 1 || int(b[0]) > max || len(b) < 1+int(b[0]) {
		return "", nil, errBadPacket
	}
	return printable(b[1 : 1+b[0]]), b[1+b[0]:], nil
}

func printable(b []byte) string {
	var s strings.Builder
	for _, c := range b {
		if c < 0x20 || c > 0x7E {
			c = '?'
		}
		s.WriteByte(c)
	}
	return s.String()
}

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
	b = append(b, hb.Code...)
	if hb.Token != ([8]byte{}) {
		b = append(b, hb.Token[:]...)
	}
	return b
}

func (a ack) encode() []byte {
	b := append(magic[:], msgAck)
	b = binary.LittleEndian.AppendUint32(b, a.Nonce)
	b = append(b, a.Code...)
	var flags byte
	if a.Reachable {
		flags |= flagReachable
	}
	b = append(b, flags, a.Interval)
	return append(b, a.Token[:]...)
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
	return a, nil
}

func encodeProbe(typ byte, token [8]byte) []byte {
	return append(append(magic[:], typ), token[:]...)
}

func parseProbe(b []byte, typ int) ([8]byte, error) {
	if packetType(b) != typ || len(b) < probeSize {
		return [8]byte{}, errBadPacket
	}
	return [8]byte(b[5:13]), nil
}

func encodeCookie(nonce uint32, cookie [8]byte) []byte {
	b := binary.LittleEndian.AppendUint32(append(magic[:], msgCookie), nonce)
	return append(b, cookie[:]...)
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

func parseGoodbye(b []byte) ([8]byte, error) {
	if packetType(b) != msgGoodbye || len(b) < goodbyeSize {
		return [8]byte{}, errBadPacket
	}
	return [8]byte(b[5:13]), nil
}

type punchAsk struct {
	Nonce  uint32
	Code   string
	Cookie [8]byte          // the last cookie message's, zeros before the first
	LAN    []netip.AddrPort // the joiner's addresses on its LAN, for a server behind the same router
}

// parseLAN reads a count and that many IPv4 addresses (4 bytes, port u16), none if they don't fit or are too many.
func parseLAN(b []byte, max int) []netip.AddrPort {
	if len(b) == 0 || int(b[0]) > max || len(b) < 1+6*int(b[0]) {
		return nil
	}
	var lan []netip.AddrPort
	for i := 0; i < int(b[0]); i++ {
		a := b[1+6*i:]
		lan = append(lan, netip.AddrPortFrom(netip.AddrFrom4([4]byte(a[:4])), binary.LittleEndian.Uint16(a[4:])))
	}
	return lan
}

func parsePunchAsk(b []byte) (punchAsk, error) {
	if packetType(b) != msgPunchAsk || len(b) < punchAskSize || b[5] != wireVersion {
		return punchAsk{}, errBadPacket
	}
	return punchAsk{Nonce: binary.LittleEndian.Uint32(b[6:]), Code: string(b[10:16]), Cookie: [8]byte(b[16:24]),
		LAN: parseLAN(b[24:], punchAskLAN)}, nil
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

// encodeAddr4 is an IPv4 address and a port as the game reads them: the address's 4 bytes, the port little-endian.
func encodeAddr4(b []byte, a netip.AddrPort) []byte {
	ip := a.Addr().As4()
	b = append(b, ip[:]...)
	return binary.LittleEndian.AppendUint16(b, a.Port())
}

func encodePunchReply(nonce uint32, status byte, host netip.AddrPort, lan []netip.AddrPort) []byte {
	b := append(magic[:], msgPunchReply)
	b = binary.LittleEndian.AppendUint32(b, nonce)
	b = append(b, status)
	if status != punchOK {
		return append(b, make([]byte, 6)...)
	}
	b = append(encodeAddr4(b, host), byte(len(lan)))
	for _, a := range lan {
		b = encodeAddr4(b, a)
	}
	return b
}

func encodePunchTo(joiner netip.AddrPort, lan []netip.AddrPort) []byte {
	b := append(encodeAddr4(append(magic[:], msgPunchTo), joiner), byte(len(lan)))
	for _, a := range lan {
		b = encodeAddr4(b, a)
	}
	return b
}
