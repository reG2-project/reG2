package main

import (
	"errors"
	"fmt"
	"log"
	"net"
	"net/netip"
	"strings"
	"sync/atomic"
	"time"
)

type udpServer struct {
	reg      *registry
	lim      *ipLimiter // per IP, for what has no valid cookie: its source may be spoofed
	proven   *ipLimiter // per IP, for heartbeats and punch requests with a valid cookie
	cookies  *cookieJar
	conn     *net.UDPConn // heartbeats and punch requests
	probe    *net.UDPConn // probes, from another port so the server's NAT mapping toward conn doesn't let them in
	interval time.Duration
	punches  punchStats
	// The last punch-to each joiner IP had for a code: one per punchEvery, so one IP can't keep a server punching
	// many of its ports
	lastPunch  map[punchKey]time.Time
	punchEvery time.Duration
	awaitDone  map[punchKey]time.Time // punch-tos sent, until their joiner's punch done or punchDoneWithin
	misses     *missBudget            // the HTTP API's
}

type punchKey struct {
	ip   netip.Addr
	code string
}

const (
	maxPunchKeys    = 1 << 16
	punchDoneWithin = 30 * time.Second
)

// punchDue tells whether ip's request for code gets a punch-to now, and counts it.
func (s *udpServer) punchDue(ip netip.Addr, code string, now time.Time) bool {
	k := punchKey{ipKey(ip), code}
	if t, ok := s.lastPunch[k]; ok && now.Sub(t) < s.punchEvery {
		return false
	}
	if len(s.lastPunch) >= maxPunchKeys {
		for k, t := range s.lastPunch {
			if now.Sub(t) >= s.punchEvery {
				delete(s.lastPunch, k)
			}
		}
		if len(s.lastPunch) >= maxPunchKeys {
			return false
		}
	}
	s.lastPunch[k] = now
	return true
}

type punchStats struct {
	asked, ok, failed atomic.Int64
	logged            [3]int64 // the counts the last summary gave
}

// summary logs the counts once they changed since the last one.
func (p *punchStats) summary() {
	if line := p.line(); line != "" {
		log.Print(line)
	}
}

func (p *punchStats) line() string {
	n := [3]int64{p.asked.Load(), p.ok.Load(), p.failed.Load()}
	if n == p.logged {
		return ""
	}
	p.logged = n
	return fmt.Sprintf("punches: asked %d, connected %d, failed %d", n[0], n[1], n[2])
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
	switch packetType(b) {
	case msgHeartbeat:
	case msgPunchAsk:
		s.punch(b, from, now)
		return
	default:
		if !s.lim.allow(from.Addr(), now) {
			return
		}
		if packetType(b) == msgPunchDone {
			s.punchDone(b, from, now)
		} else if token, err := parseGoodbye(b); err == nil {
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

// punch has the server of a code send to a joiner's address, so its NAT lets the joiner's packets in, and tells the
// joiner where to connect: the server's heartbeat address, after its LAN addresses when both share a public IP (a
// router that doesn't loop back can't take the joiner to the public one). Then the server also punches the joiner's
// LAN addresses, which its own firewall would otherwise drop. The joiner's answer is smaller than its request.
func (s *udpServer) punch(b []byte, from netip.AddrPort, now time.Time) {
	ask, err := parsePunchAsk(b)
	if err != nil {
		return
	}
	// A proven source only: the server's punches go to the address asking
	proven, ok := s.allow(from, ask.Cookie, now)
	if !ok {
		return
	}
	if !proven {
		s.conn.WriteToUDPAddrPort(encodeCookie(ask.Nonce, s.cookies.cookie(from, now)), from)
		return
	}
	// The same budget for unknown codes as GET /code, or codes could be guessed here; past it no answer
	if !s.misses.open(from.Addr(), now) {
		return
	}
	h, ok := s.reg.hostAddr(ask.Code)
	lan, joinerLAN := h.LAN, ask.LAN
	if h.Addr.Addr() != from.Addr() {
		lan, joinerLAN = nil, nil
	}
	switch {
	case !ok:
		s.misses.miss(from.Addr(), now)
		s.conn.WriteToUDPAddrPort(encodePunchReply(ask.Nonce, punchNoCode, h.Addr, nil), from)
	case !from.Addr().Is4() || !h.Addr.Addr().Is4():
		s.conn.WriteToUDPAddrPort(encodePunchReply(ask.Nonce, punchNotIPv4, h.Addr, nil), from)
	default:
		if s.punchDue(from.Addr(), ask.Code, now) {
			s.punches.asked.Add(1)
			s.awaitPunchDone(punchKey{ipKey(from.Addr()), ask.Code}, now)
			s.conn.WriteToUDPAddrPort(encodePunchTo(from, joinerLAN, h.Seq, h.Token), h.Addr)
		}
		s.conn.WriteToUDPAddrPort(encodePunchReply(ask.Nonce, punchOK, h.Addr, lan), from)
	}
}

// awaitPunchDone lets one punch done from the joiner count, within punchDoneWithin.
func (s *udpServer) awaitPunchDone(k punchKey, now time.Time) {
	if s.awaitDone == nil {
		s.awaitDone = map[punchKey]time.Time{}
	}
	if len(s.awaitDone) >= maxPunchKeys {
		for k, t := range s.awaitDone {
			if now.Sub(t) >= punchDoneWithin {
				delete(s.awaitDone, k)
			}
		}
		if len(s.awaitDone) >= maxPunchKeys {
			return
		}
	}
	s.awaitDone[k] = now
}

// punchDone is a joiner's word on how its punch went: only counted, once per punch-to its IP had for the code.
func (s *udpServer) punchDone(b []byte, from netip.AddrPort, now time.Time) {
	if len(b) < punchDoneSize {
		return
	}
	k := punchKey{ipKey(from.Addr()), strings.ToUpper(string(b[5:11]))}
	if t, ok := s.awaitDone[k]; !ok || now.Sub(t) >= punchDoneWithin {
		return
	}
	delete(s.awaitDone, k)
	if b[11] == 1 {
		s.punches.ok.Add(1)
	} else {
		s.punches.failed.Add(1)
	}
}
