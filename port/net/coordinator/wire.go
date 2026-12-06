package main

import (
	"encoding/binary"
	"errors"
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

	wireVersion = 1

	flagPassword  = 1 << 0
	flagUnlisted  = 1 << 1
	flagReachable = 1 << 0

	maxName  = 32
	maxMap   = 20
	maxBuild = 40

	ackSize    = 5 + 4 + 6 + 1 + 1 + 8
	probeSize  = 5 + 8
	cookieSize = 5 + 4 + 8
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
	return append(b, hb.Cookie[:]...)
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
