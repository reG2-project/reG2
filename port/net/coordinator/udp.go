package main

import (
	"errors"
	"net"
	"net/netip"
	"time"
)

type udpServer struct {
	reg      *registry
	lim      *ipLimiter // per IP, for what has no valid cookie: its source may be spoofed
	proven   *ipLimiter // per IP, for heartbeats with a valid cookie
	cookies  *cookieJar
	conn     *net.UDPConn // heartbeats
	probe    *net.UDPConn // probes, from another port so the server's NAT mapping toward conn doesn't let them in
	interval time.Duration
}

func (s *udpServer) serve() {
	buf := make([]byte, 1500)
	for {
		n, from, err := s.conn.ReadFromUDPAddrPort(buf)
		if err != nil {
			if isClosed(err) {
				return
			}
			continue
		}
		s.handle(buf[:n], netip.AddrPortFrom(from.Addr().Unmap(), from.Port()))
	}
}

// allow spends from's budget: the proven one with a valid cookie, which spoofed packets can't spend, so a flood from a
// server's IP can't starve its heartbeats.
func (s *udpServer) allow(from netip.AddrPort, cookie [8]byte, now time.Time) (proven, ok bool) {
	if s.cookies.valid(from, cookie, now) {
		return true, s.proven.allow(from.Addr(), now)
	}
	return false, s.lim.allow(from.Addr(), now)
}

// To an unproven source, every answer is no larger than its request, so the coordinator can't amplify a spoofed
// flood. A heartbeat without a valid cookie only gets one; the ack and probe go to proven sources.
func (s *udpServer) handle(b []byte, from netip.AddrPort) {
	now := time.Now()
	if packetType(b) != msgHeartbeat {
		if !s.lim.allow(from.Addr(), now) {
			return
		}
		if token, err := parseGoodbye(b); err == nil {
			s.reg.goodbye(from, token)
		}
		return
	}
	if len(b) < ackSize || !from.Addr().Is4() {
		return
	}
	hb, err := parseHeartbeat(b)
	if err != nil {
		return
	}
	proven, ok := s.allow(from, hb.Cookie, now)
	if !ok {
		return
	}
	if !proven {
		s.conn.WriteToUDPAddrPort(encodeCookie(hb.Nonce, s.cookies.cookie(from, now)), from)
		return
	}
	a, p, err := s.reg.heartbeat(from, hb, now)
	if err != nil {
		return
	}
	a.Interval = byte(s.interval / time.Second)
	s.conn.WriteToUDPAddrPort(a.encode(), from)
	if !s.cookies.current(from, hb.Cookie, now) {
		// The next cookie before this one runs out, so a server never needs the unproven budget a flood can spend
		s.conn.WriteToUDPAddrPort(encodeCookie(hb.Nonce, s.cookies.cookie(from, now)), from)
	}
	if p != nil {
		s.sendProbe(*p)
	}
}

func (s *udpServer) sendProbe(p probe) {
	s.probe.WriteToUDPAddrPort(encodeProbe(msgProbe, p.Token), p.Addr)
}

func (s *udpServer) serveProbeReplies() {
	buf := make([]byte, 64)
	for {
		n, from, err := s.probe.ReadFromUDPAddrPort(buf)
		if err != nil {
			if isClosed(err) {
				return
			}
			continue
		}
		// No rate limit: nothing is sent back, and a reply counts only with its probe's random token
		from = netip.AddrPortFrom(from.Addr().Unmap(), from.Port())
		if token, err := parseProbe(buf[:n], msgProbeReply); err == nil {
			s.reg.probeReply(from, token, time.Now())
		}
	}
}

// tick expires listings and sends the probes due.
func (s *udpServer) tick(now time.Time) {
	_, probes := s.reg.tick(now)
	for _, p := range probes {
		s.sendProbe(p)
	}
}

func isClosed(err error) bool { return errors.Is(err, net.ErrClosed) }
