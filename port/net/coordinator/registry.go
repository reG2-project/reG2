package main

import (
	"crypto/hmac"
	"crypto/rand"
	"crypto/sha256"
	"errors"
	"log"
	"net/netip"
	"sort"
	"strings"
	"sync"
	"time"
)

// No 0/O, 1/I/L, 2/Z, 8/B, 5/S, U/V: a code is read aloud or copied by hand.
const codeAlphabet = "23456789ACDEFGHJKMNPQRTUWXY"
const codeLen = 6

func newCode() string {
	b := make([]byte, 0, codeLen)
	var x [1]byte
	for len(b) < codeLen {
		rand.Read(x[:])
		// 243 is the largest multiple of 27 below 256, so every letter is equally likely.
		if x[0] < 243 {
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
	CodeKey       [32]byte // the key of the codes' proofs, kept across restarts (-key-file)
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
	PunchSeq   uint32 // the last punch-to's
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
	Reachable bool   `json:"reachable"`
	Mode      string `json:"mode,omitempty"`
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
	byCode  map[string]*listing
	byProbe map[[8]byte]*listing
	perIP   map[netip.Addr]int
	deny    *denyList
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

// codeProof is what the acks give a code's server: a heartbeat naming the code with it is that server's.
func (r *registry) codeProof(code string) [8]byte {
	m := hmac.New(sha256.New, r.cfg.CodeKey[:])
	m.Write([]byte("reG2 code " + code))
	return [8]byte(m.Sum(nil))
}

// heartbeat registers or refreshes the listing of addr. A heartbeat naming a code with its proof gets it back, or takes
// its listing over from another address (the server's NAT mapping or public IP changed). A new listing, or one whose
// public address changed, gets its probe at once.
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
	proof := r.codeProof(hb.Code)
	owned := hb.Code != "" && hmac.Equal(hb.Proof[:], proof[:])
	if old := r.byCode[hb.Code]; l == nil && owned && old != nil {
		if old.Addr.Addr() != addr.Addr() && r.perIP[addr.Addr()] >= r.cfg.MaxPerIP {
			return ack{}, nil, errTooMany
		}
		log.Printf("listing %s: taken over by %s from %s", old.Code, addr.Addr(), old.Addr.Addr())
		r.unindexAddr(old)
		old.Addr = addr
		r.indexAddr(old)
		l = old
	}
	if l == nil {
		if r.perIP[addr.Addr()] >= r.cfg.MaxPerIP || len(r.byAddr) >= r.cfg.MaxListings {
			return ack{}, nil, errTooMany
		}
		l = &listing{Addr: addr, Public: publicAddr(addr, hb)}
		if owned {
			l.Code = hb.Code
		}
		for l.Code == "" || r.byCode[l.Code] != nil {
			l.Code = newCode()
		}
		rand.Read(l.Token[:])
		r.byCode[l.Code] = l
		r.indexAddr(l)
		p = r.startProbe(l, now)
		log.Printf("listing %s: %q from %s", l.Code, hb.Name, addr.Addr())
	}
	if pub := publicAddr(addr, hb); pub != l.Public {
		l.Public, l.LastReply = pub, time.Time{}
		p = r.startProbe(l, now)
	}
	l.HB, l.LastSeen = hb, now
	return ack{Nonce: hb.Nonce, Code: l.Code, Reachable: r.reachable(l, now), Token: l.Token, Proof: r.codeProof(l.Code)}, p, nil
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

func (r *registry) indexAddr(l *listing) {
	r.byAddr[l.Addr] = l
	r.perIP[l.Addr.Addr()]++
}

func (r *registry) unindexAddr(l *listing) {
	delete(r.byAddr, l.Addr)
	if r.perIP[l.Addr.Addr()]--; r.perIP[l.Addr.Addr()] <= 0 {
		delete(r.perIP, l.Addr.Addr())
	}
}

func (r *registry) remove(l *listing, why string) {
	log.Printf("listing %s: dropped (%s), %q from %s", l.Code, why, l.HB.Name, l.Addr.Addr())
	r.unindexAddr(l)
	delete(r.byCode, l.Code)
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

// tick drops listings whose heartbeats stopped and returns their codes, with the probes now due.
func (r *registry) tick(now time.Time) (expired []string, probes []probe) {
	r.mu.Lock()
	defer r.mu.Unlock()
	for _, l := range r.byAddr {
		if now.Sub(l.LastSeen) >= r.cfg.TTL {
			r.remove(l, "no heartbeat")
			expired = append(expired, l.Code)
		} else if now.Sub(l.ProbeSent) >= r.cfg.ProbeInterval {
			probes = append(probes, *r.startProbe(l, now))
		}
	}
	return expired, probes
}

func (r *registry) entry(l *listing, now time.Time) Entry {
	e := Entry{Name: l.HB.Name, Map: l.HB.Map, Players: l.HB.Players, Max: l.HB.Max, Version: l.HB.Build,
		Code: l.Code, Reachable: r.reachable(l, now),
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

// host is what a punch needs of the server of a code.
type host struct {
	Addr  netip.AddrPort   // where it sends its heartbeats from: the mapping its NAT keeps open
	LAN   []netip.AddrPort // its LAN addresses
	Token [8]byte          // its listing's, the key of the punch-to's MAC
	Seq   uint32           // the next punch-to's sequence number
}

// hostAddr returns the server of code, and spends a punch-to sequence number of its listing.
func (r *registry) hostAddr(code string) (host, bool) {
	r.mu.Lock()
	defer r.mu.Unlock()
	l := r.byCode[code]
	if l == nil {
		return host{}, false
	}
	l.PunchSeq++
	return host{Addr: l.Addr, LAN: l.HB.LAN, Token: l.Token, Seq: l.PunchSeq}, true
}
