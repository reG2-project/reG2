package main

import (
	"crypto/rand"
	"errors"
	"net/netip"
	"sort"
	"strings"
	"sync"
	"time"
)

// No 0/O, 1/I/L: a code is read aloud or copied by hand.
const codeAlphabet = "23456789ABCDEFGHJKMNPQRSTUVWXYZ"
const codeLen = 6

func newCode() string {
	b := make([]byte, 0, codeLen)
	var x [1]byte
	for len(b) < codeLen {
		rand.Read(x[:])
		// 248 is the largest multiple of 31 below 256, so every letter is equally likely.
		if x[0] < 248 {
			b = append(b, codeAlphabet[int(x[0])%len(codeAlphabet)])
		}
	}
	return string(b)
}

func validCode(c string) bool {
	if len(c) != codeLen {
		return false
	}
	for _, ch := range c {
		if !strings.ContainsRune(codeAlphabet, ch) {
			return false
		}
	}
	return true
}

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
	Code       string
	Token      [8]byte
	HB         heartbeat
	LastSeen   time.Time
	ProbeSent  time.Time
	ProbeToken [8]byte
	LastReply  time.Time
}

// Entry is a listing as the HTTP API shows it.
type Entry struct {
	Name      string `json:"name"`
	Map       string `json:"map"`
	Players   int    `json:"players"`
	Max       int    `json:"max"`
	Version   string `json:"version"`
	Code      string `json:"code"`
	Address   string `json:"address,omitempty"`
	Region    string `json:"region"`
	Reachable bool   `json:"reachable"`
	Password  bool   `json:"password"`
	Mode      string `json:"mode,omitempty"`
}

type probe struct {
	Addr  netip.AddrPort
	Token [8]byte
}

var errTooMany = errors.New("too many listings")

type registry struct {
	cfg     registryConfig
	mu      sync.Mutex
	byAddr  map[netip.AddrPort]*listing
	byCode  map[string]*listing
	byProbe map[[8]byte]*listing
	perIP   map[netip.Addr]int
	gone    []string // codes of listings ended by a goodbye since the last tick
}

func newRegistry(cfg registryConfig) *registry {
	return &registry{cfg: cfg, byAddr: map[netip.AddrPort]*listing{}, byCode: map[string]*listing{}, byProbe: map[[8]byte]*listing{},
		perIP: map[netip.Addr]int{}}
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
	l := r.byAddr[addr]
	var p *probe
	if l == nil {
		// The same server from a new address (its NAT's mapping or its public IP changed): its code moves with it
		moved := r.byCode[hb.Code]
		if moved != nil && (hb.Token == [8]byte{} || moved.Token != hb.Token) {
			moved = nil
		}
		sameIP, all := r.perIP[addr.Addr()], len(r.byAddr)
		if moved != nil {
			all--
			if moved.Addr.Addr() == addr.Addr() {
				sameIP--
			}
		}
		if sameIP >= r.cfg.MaxPerIP || all >= r.cfg.MaxListings {
			return ack{}, nil, errTooMany
		}
		if moved != nil {
			r.remove(moved)
		}
		l = &listing{Addr: addr, Public: publicAddr(addr, hb), Code: hb.Code}
		for l.Code == "" || r.byCode[l.Code] != nil {
			l.Code = newCode()
		}
		rand.Read(l.Token[:])
		if moved != nil {
			l.Token = moved.Token
		}
		r.byAddr[addr], r.byCode[l.Code] = l, l
		r.perIP[addr.Addr()]++
		p = r.startProbe(l, now)
	}
	if pub := publicAddr(addr, hb); pub != l.Public {
		l.Public, l.LastReply = pub, time.Time{}
		p = r.startProbe(l, now)
	}
	l.HB, l.LastSeen = hb, now
	return ack{Nonce: hb.Nonce, Code: l.Code, Reachable: r.reachable(l, now), Token: l.Token}, p, nil
}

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

func (r *registry) remove(l *listing) {
	delete(r.byAddr, l.Addr)
	delete(r.byCode, l.Code)
	delete(r.byProbe, l.ProbeToken)
	if r.perIP[l.Addr.Addr()]--; r.perIP[l.Addr.Addr()] <= 0 {
		delete(r.perIP, l.Addr.Addr())
	}
}

// goodbye drops the listing of addr at once when token is the one its acks carry.
func (r *registry) goodbye(addr netip.AddrPort, token [8]byte) bool {
	r.mu.Lock()
	defer r.mu.Unlock()
	l := r.byAddr[addr]
	if l == nil || l.Token != token {
		return false
	}
	r.remove(l)
	r.gone = append(r.gone, l.Code)
	return true
}

// tick drops listings whose heartbeats stopped and returns their codes and those of goodbyes, with the probes now due.
func (r *registry) tick(now time.Time) (expired []string, probes []probe) {
	r.mu.Lock()
	defer r.mu.Unlock()
	expired, r.gone = r.gone, nil
	for _, l := range r.byAddr {
		if now.Sub(l.LastSeen) >= r.cfg.TTL {
			r.remove(l)
			expired = append(expired, l.Code)
		} else if now.Sub(l.ProbeSent) >= r.cfg.ProbeInterval {
			probes = append(probes, *r.startProbe(l, now))
		}
	}
	return expired, probes
}

func (r *registry) entry(l *listing, now time.Time) Entry {
	e := Entry{Name: l.HB.Name, Map: l.HB.Map, Players: l.HB.Players, Max: l.HB.Max, Version: l.HB.Build,
		Code: l.Code, Reachable: r.reachable(l, now), Password: l.HB.Flags&flagPassword != 0,
		Mode: [4]string{"", "frags", "points", "tag"}[l.HB.Flags>>flagModeShift&3]}
	if e.Reachable {
		e.Address = l.Public.String()
	}
	return e
}

// list returns the public listings, the fullest first.
func (r *registry) list(now time.Time) []Entry {
	r.mu.Lock()
	out := make([]Entry, 0, len(r.byAddr))
	for _, l := range r.byAddr {
		if l.HB.Flags&flagUnlisted == 0 {
			out = append(out, r.entry(l, now))
		}
	}
	r.mu.Unlock()
	sort.Slice(out, func(i, j int) bool {
		if out[i].Players != out[j].Players {
			return out[i].Players > out[j].Players
		}
		return out[i].Code < out[j].Code
	})
	return out
}

func (r *registry) lookup(code string, now time.Time) (Entry, bool) {
	r.mu.Lock()
	defer r.mu.Unlock()
	l := r.byCode[code]
	if l == nil {
		return Entry{}, false
	}
	return r.entry(l, now), true
}

// hostAllowed tells whether token is the one the coordinator gave the server of code.
func (r *registry) hostAllowed(code string, token [8]byte) bool {
	r.mu.Lock()
	defer r.mu.Unlock()
	l := r.byCode[code]
	return l != nil && l.Token == token
}

// hostAddr returns where the server of code sends its heartbeats from (the mapping its NAT keeps open) and its LAN
// addresses.
func (r *registry) hostAddr(code string) (netip.AddrPort, []netip.AddrPort, bool) {
	r.mu.Lock()
	defer r.mu.Unlock()
	l := r.byCode[code]
	if l == nil {
		return netip.AddrPort{}, nil, false
	}
	return l.Addr, l.HB.LAN, true
}
