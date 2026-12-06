package main

import (
	"errors"
	"log"
	"net"
	"net/netip"
	"sync/atomic"
	"time"

	"golang.org/x/time/rate"
)

type udpServer struct {
	reg      *registry
	lim      *ipLimiter
	cookies  *cookieJar
	conn     *net.UDPConn // heartbeats and punch requests
	probe    *net.UDPConn // probes, from another port so the server's NAT mapping toward conn doesn't let them in
	interval time.Duration
	punches  punchStats
	ipMisses *ipLimiter    // the HTTP API's: unknown codes asked per IP
	misses   *rate.Limiter // and from all IPs
}

type punchStats struct {
	asked, ok, failed atomic.Int64
	logged            [3]int64 // the counts the last summary gave
}

// summary logs the counts once they changed since the last one.
func (p *punchStats) summary() {
	n := [3]int64{p.asked.Load(), p.ok.Load(), p.failed.Load()}
	if n != p.logged {
		log.Printf("punches: asked %d, connected %d, failed %d", n[0], n[1], n[2])
		p.logged = n
	}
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
		from = netip.AddrPortFrom(from.Addr().Unmap(), from.Port())
		if s.lim.allow(from.Addr(), time.Now()) {
			s.handle(buf[:n], from)
		}
	}
}

// To an unproven source, every answer is no larger than its request, so the coordinator can't amplify a spoofed
// flood. A heartbeat without a valid cookie only gets one; the ack and probe go to proven sources.
func (s *udpServer) handle(b []byte, from netip.AddrPort) {
	switch packetType(b) {
	case msgPunchAsk:
		s.punch(b, from)
		return
	case msgPunchDone:
		s.punchDone(b)
		return
	case msgGoodbye:
		if token, err := parseGoodbye(b); err == nil {
			s.reg.goodbye(from, token)
		}
		return
	}
	if packetType(b) != msgHeartbeat || len(b) < ackSize || !from.Addr().Is4() {
		return
	}
	hb, err := parseHeartbeat(b)
	if err != nil {
		return
	}
	now := time.Now()
	if !s.cookies.valid(from, hb.Cookie, now) {
		s.conn.WriteToUDPAddrPort(encodeCookie(hb.Nonce, s.cookies.cookie(from, now)), from)
		return
	}
	a, p, err := s.reg.heartbeat(from, hb, now)
	if err != nil {
		return
	}
	a.Interval = byte(s.interval / time.Second)
	s.conn.WriteToUDPAddrPort(a.encode(), from)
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
		from = netip.AddrPortFrom(from.Addr().Unmap(), from.Port())
		if !s.lim.allow(from.Addr(), time.Now()) {
			continue
		}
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

// punch has the server of a code send to a joiner's address, so its NAT lets the joiner's packets in, and tells the
// joiner where to connect: the server's heartbeat address, after its LAN addresses when both share a public IP (a
// router that doesn't loop back can't take the joiner to the public one). Then the server also punches the joiner's
// LAN addresses, which its own firewall would otherwise drop. The joiner's answer is smaller than its request.
func (s *udpServer) punch(b []byte, from netip.AddrPort) {
	ask, err := parsePunchAsk(b)
	if err != nil {
		return
	}
	// A proven source only: the server's punches go to the address asking
	now := time.Now()
	if !s.cookies.valid(from, ask.Cookie, now) {
		s.conn.WriteToUDPAddrPort(encodeCookie(ask.Nonce, s.cookies.cookie(from, now)), from)
		return
	}
	// The same budget for unknown codes as GET /code, or codes could be guessed here; past it no answer
	if s.ipMisses.tokens(from.Addr(), now) < 1 {
		return
	}
	host, lan, ok := s.reg.hostAddr(ask.Code)
	joinerLAN := ask.LAN
	if host.Addr() != from.Addr() {
		lan, joinerLAN = nil, nil
	}
	switch {
	case !ok:
		s.ipMisses.allow(from.Addr(), now)
		if s.misses.Allow() {
			s.conn.WriteToUDPAddrPort(encodePunchReply(ask.Nonce, punchNoCode, host, nil), from)
		}
	case !from.Addr().Is4() || !host.Addr().Is4():
		s.conn.WriteToUDPAddrPort(encodePunchReply(ask.Nonce, punchNotIPv4, host, nil), from)
	default:
		s.punches.asked.Add(1)
		s.conn.WriteToUDPAddrPort(encodePunchTo(from, joinerLAN), host)
		s.conn.WriteToUDPAddrPort(encodePunchReply(ask.Nonce, punchOK, host, lan), from)
	}
}

// punchDone is a joiner's word on how its punch went: only counted, as anyone can send it.
func (s *udpServer) punchDone(b []byte) {
	if len(b) < punchDoneSize {
		return
	}
	if b[11] == 1 {
		s.punches.ok.Add(1)
	} else {
		s.punches.failed.Add(1)
	}
}
