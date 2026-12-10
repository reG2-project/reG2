package main

import (
	"crypto/rand"
	"errors"
	"log"
	"net/netip"
	"sort"
	"sync"
	"time"
)

type registryConfig struct {
	TTL           time.Duration // a listing without a heartbeat for this long goes
	ProbeInterval time.Duration
	MaxPerIP      int
	MaxListings   int
}

// A listing is reachable while one of its last two probes was answered.
func (c registryConfig) reachableFor() time.Duration { return 2*c.ProbeInterval + 5*time.Second }

type listing struct {
	Addr       netip.AddrPort // the heartbeat's source
	Public     netip.AddrPort // where players join: Addr, or its IP and the heartbeat's public port
	Token      [8]byte
	HB         heartbeat
	LastSeen   time.Time
	ProbeSent  time.Time
	ProbeToken [8]byte
	LastReply  time.Time
}

// Entry is a listing as the HTTP API shows it.
type Entry struct {
	Name     string `json:"name"`
	Map      string `json:"map"`
	Players  int    `json:"players"`
	Max      int    `json:"max"`
	Version  string `json:"version"`
	Mode     string `json:"mode"`
	Password bool   `json:"password"`
	Address  string `json:"address"`
}

type probe struct {
	Addr  netip.AddrPort
	Token [8]byte
}

var (
	errTooMany = errors.New("too many listings")
	errDenied  = errors.New("denied")
)

type registry struct {
	cfg     registryConfig
	mu      sync.Mutex
	byAddr  map[netip.AddrPort]*listing
	byProbe map[[8]byte]*listing
	perIP   map[netip.Addr]int
	deny    *denyList
}

func newRegistry(cfg registryConfig) *registry {
	return &registry{cfg: cfg, byAddr: map[netip.AddrPort]*listing{}, byProbe: map[[8]byte]*listing{}, perIP: map[netip.Addr]int{}}
}

func publicAddr(addr netip.AddrPort, hb heartbeat) netip.AddrPort {
	if hb.PublicPort != 0 {
		return netip.AddrPortFrom(addr.Addr(), hb.PublicPort)
	}
	return addr
}

// heartbeat registers or refreshes the listing of addr. A new listing, or one whose public address changed, gets its
// probe at once.
func (r *registry) heartbeat(addr netip.AddrPort, hb heartbeat, now time.Time) (ack, *probe, error) {
	r.mu.Lock()
	defer r.mu.Unlock()
	if r.deny.denied(addr.Addr(), hb.Name) {
		if l := r.byAddr[addr]; l != nil {
			r.remove(l, "denied")
		}
		return ack{}, nil, errDenied
	}
	l := r.byAddr[addr]
	var p *probe
	if l == nil {
		if r.perIP[addr.Addr()] >= r.cfg.MaxPerIP || len(r.byAddr) >= r.cfg.MaxListings {
			return ack{}, nil, errTooMany
		}
		l = &listing{Addr: addr, Public: publicAddr(addr, hb)}
		rand.Read(l.Token[:])
		r.byAddr[addr] = l
		r.perIP[addr.Addr()]++
		p = r.startProbe(l, now)
		log.Printf("listing %s: %q", addr, hb.Name)
	}
	if pub := publicAddr(addr, hb); pub != l.Public {
		l.Public, l.LastReply = pub, time.Time{}
		p = r.startProbe(l, now)
	}
	l.HB, l.LastSeen = hb, now
	reachable := r.reachable(l, now)
	return ack{Nonce: hb.Nonce, Reachable: reachable, Listed: listed(l, reachable), Token: l.Token, Public: l.Public}, p, nil
}

// listed: public and reachable, so every listed game can be joined and pinged.
func listed(l *listing, reachable bool) bool { return reachable && l.HB.Flags&flagPrivate == 0 }

func (r *registry) startProbe(l *listing, now time.Time) *probe {
	delete(r.byProbe, l.ProbeToken)
	rand.Read(l.ProbeToken[:])
	r.byProbe[l.ProbeToken] = l
	l.ProbeSent = now
	return &probe{Addr: l.Public, Token: l.ProbeToken}
}

func (r *registry) reachable(l *listing, now time.Time) bool {
	return !l.LastReply.IsZero() && now.Sub(l.LastReply) < r.cfg.reachableFor()
}

// probeReply marks the listing whose probe carried token reachable, when the reply comes from its IP.
// The port may differ: a NAT that changes ports answers from another port than the heartbeat's.
func (r *registry) probeReply(from netip.AddrPort, token [8]byte, now time.Time) bool {
	r.mu.Lock()
	defer r.mu.Unlock()
	l := r.byProbe[token]
	if l == nil || l.Addr.Addr() != from.Addr() {
		return false
	}
	l.LastReply = now
	return true
}

func (r *registry) remove(l *listing, why string) {
	log.Printf("listing %s: dropped (%s), %q", l.Addr, why, l.HB.Name)
	delete(r.byAddr, l.Addr)
	if r.perIP[l.Addr.Addr()]--; r.perIP[l.Addr.Addr()] <= 0 {
		delete(r.perIP, l.Addr.Addr())
	}
	delete(r.byProbe, l.ProbeToken)
}

// goodbye drops the listing of addr at once when token is the one its acks carry.
func (r *registry) goodbye(addr netip.AddrPort, token [8]byte) bool {
	r.mu.Lock()
	defer r.mu.Unlock()
	l := r.byAddr[addr]
	if l == nil || l.Token != token {
		return false
	}
	r.remove(l, "goodbye")
	return true
}

// setDeny takes a new deny list and drops the listings it denies.
func (r *registry) setDeny(d *denyList) {
	r.mu.Lock()
	defer r.mu.Unlock()
	r.deny = d
	for _, l := range r.byAddr {
		if d.denied(l.Addr.Addr(), l.HB.Name) {
			r.remove(l, "denied")
		}
	}
}

// tick drops listings whose heartbeats stopped and returns their addresses, with the probes now due.
func (r *registry) tick(now time.Time) (expired []netip.AddrPort, probes []probe) {
	r.mu.Lock()
	defer r.mu.Unlock()
	for _, l := range r.byAddr {
		if now.Sub(l.LastSeen) >= r.cfg.TTL {
			r.remove(l, "no heartbeat")
			expired = append(expired, l.Addr)
		} else if now.Sub(l.ProbeSent) >= r.cfg.ProbeInterval {
			probes = append(probes, *r.startProbe(l, now))
		}
	}
	return expired, probes
}

// list returns the listed games, the fullest first.
func (r *registry) list(now time.Time) []Entry {
	r.mu.Lock()
	out := make([]Entry, 0, len(r.byAddr))
	for _, l := range r.byAddr {
		if listed(l, r.reachable(l, now)) {
			out = append(out, Entry{Name: l.HB.Name, Map: l.HB.Map, Players: l.HB.Players, Max: l.HB.Max, Version: l.HB.Build,
				Mode: [4]string{"", "frags", "points", "tag"}[l.HB.Flags>>flagModeShift&3], Password: l.HB.Flags&flagPassword != 0,
				Address: l.Public.String()})
		}
	}
	r.mu.Unlock()
	sort.Slice(out, func(i, j int) bool {
		if out[i].Players != out[j].Players {
			return out[i].Players > out[j].Players
		}
		return out[i].Address < out[j].Address
	})
	return out
}
