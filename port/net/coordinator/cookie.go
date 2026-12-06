package main

import (
	"crypto/hmac"
	"crypto/rand"
	"crypto/sha256"
	"encoding/binary"
	"net/netip"
	"time"
)

// cookieSlice is how long a cookie stays the current one; the previous slice's is still accepted.
const cookieSlice = time.Minute

// cookieJar makes the cookies that prove a heartbeat's source receives what is sent to it, without keeping state
// for unproven sources (as SYN cookies and QUIC Retry): an HMAC of the address and the time slice.
type cookieJar struct {
	key [32]byte
}

func newCookieJar() *cookieJar {
	j := &cookieJar{}
	rand.Read(j.key[:])
	return j
}

func (j *cookieJar) at(addr netip.AddrPort, slice int64) [8]byte {
	m := hmac.New(sha256.New, j.key[:])
	ip := addr.Addr().As16()
	m.Write(ip[:])
	var b [10]byte
	binary.LittleEndian.PutUint16(b[:], addr.Port())
	binary.LittleEndian.PutUint64(b[2:], uint64(slice))
	m.Write(b[:])
	return [8]byte(m.Sum(nil))
}

func slice(now time.Time) int64 { return now.Unix() / int64(cookieSlice/time.Second) }

func (j *cookieJar) cookie(addr netip.AddrPort, now time.Time) [8]byte { return j.at(addr, slice(now)) }

func (j *cookieJar) valid(addr netip.AddrPort, c [8]byte, now time.Time) bool {
	return j.current(addr, c, now) || j.previous(addr, c, now)
}

func (j *cookieJar) current(addr netip.AddrPort, c [8]byte, now time.Time) bool {
	cur := j.at(addr, slice(now))
	return hmac.Equal(c[:], cur[:])
}

func (j *cookieJar) previous(addr netip.AddrPort, c [8]byte, now time.Time) bool {
	prev := j.at(addr, slice(now)-1)
	return hmac.Equal(c[:], prev[:])
}
