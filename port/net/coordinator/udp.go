package main

import (
	"errors"
	"net"
	"net/netip"
	"time"

	"github.com/pion/stun/v3"
)

type udpServer struct {
	reg      *registry
	lim      *ipLimiter
	cookies  *cookieJar
	conn     *net.UDPConn // STUN and heartbeats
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
		from = netip.AddrPortFrom(from.Addr().Unmap(), from.Port())
		if s.lim.allow(from.Addr(), time.Now()) {
			s.handle(buf[:n], from)
		}
	}
}

// To an unproven source, every answer but STUN's is no larger than its request, so the coordinator can't amplify a
// spoofed flood. A STUN answer is 32 or 44 bytes to a bare 20-byte request, as browsers and libjuice send: the per-IP
// rate limit bounds it. A heartbeat without a valid cookie only gets one; the ack and probe go to proven sources.
func (s *udpServer) handle(b []byte, from netip.AddrPort) {
	if stun.IsMessage(b) {
		if resp := stunAnswer(b, from); resp != nil {
			s.conn.WriteToUDPAddrPort(resp, from)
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

func stunAnswer(b []byte, from netip.AddrPort) []byte {
	req := &stun.Message{Raw: append([]byte(nil), b...)}
	if req.Decode() != nil || req.Type != stun.BindingRequest {
		return nil
	}
	resp, err := stun.Build(stun.NewTransactionIDSetter(req.TransactionID), stun.BindingSuccess,
		&stun.XORMappedAddress{IP: from.Addr().AsSlice(), Port: int(from.Port())})
	if err != nil {
		return nil
	}
	return resp.Raw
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

// tick expires listings, sends the probes due and returns the expired codes.
func (s *udpServer) tick(now time.Time) []string {
	expired, probes := s.reg.tick(now)
	for _, p := range probes {
		s.sendProbe(p)
	}
	return expired
}

func isClosed(err error) bool { return errors.Is(err, net.ErrClosed) }
