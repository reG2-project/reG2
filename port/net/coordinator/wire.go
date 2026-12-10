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
	msgGoodbye    = 13

	wireVersion = 2 // the lowest taken: a later version only appends fields

	flagPassword  = 1 << 0
	flagPrivate   = 1 << 1
	flagModeShift = 2 // bits 2-3: the game type, 1 frags, 2 points, 3 tag, 0 unknown

	ackReachable = 1 << 0
	ackListed    = 1 << 1

	maxName  = 32
	maxMap   = 20
	maxBuild = 40

	ackSize     = 5 + 4 + 1 + 1 + 8 + 6
	probeSize   = 5 + 8
	cookieSize  = 5 + 4 + 8
	goodbyeSize = 5 + 8

	maxPlayers = 10 // the game's NET_MAX_PLAYERS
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
	Cookie     [8]byte // the last cookie message's, zeros before the first
}

type ack struct {
	Nonce     uint32
	Reachable bool
	Listed    bool
	Interval  byte
	Token     [8]byte
	Public    netip.AddrPort // the server's address as the coordinator sees it, with the port it probes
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
	if packetType(b) != msgHeartbeat || len(b) < 5+1+4+2+3+3 || b[5] < wireVersion {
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
	if len(rest) < len(hb.Cookie) {
		return hb, errBadPacket
	}
	hb.Cookie = [8]byte(rest)
	if hb.Name = strings.TrimSpace(hb.Name); hb.Name == "" {
		return hb, errBadPacket
	}
	hb.Map = strings.TrimSpace(hb.Map)
	hb.Max = min(hb.Max, maxPlayers)
	hb.Players = min(hb.Players, hb.Max)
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

// encodeAddr4 is an IPv4 address and a port as the game reads them: the address's 4 bytes, the port little-endian.
func encodeAddr4(b []byte, a netip.AddrPort) []byte {
	ip := a.Addr().As4()
	b = append(b, ip[:]...)
	return binary.LittleEndian.AppendUint16(b, a.Port())
}

func (a ack) encode() []byte {
	b := append(magic[:], msgAck)
	b = binary.LittleEndian.AppendUint32(b, a.Nonce)
	var flags byte
	if a.Reachable {
		flags |= ackReachable
	}
	if a.Listed {
		flags |= ackListed
	}
	b = append(b, flags, a.Interval)
	b = append(b, a.Token[:]...)
	return encodeAddr4(b, a.Public)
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

func parseGoodbye(b []byte) ([8]byte, error) {
	if packetType(b) != msgGoodbye || len(b) < goodbyeSize {
		return [8]byte{}, errBadPacket
	}
	return [8]byte(b[5:13]), nil
}
