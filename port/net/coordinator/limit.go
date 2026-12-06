package main

import (
	"net"
	"net/http"
	"net/netip"
	"sync"
	"time"

	"golang.org/x/time/rate"
)

// ipKey is what the per-IP limits count: an IPv4 address, or an IPv6 /64, which one host often gets whole.
func ipKey(ip netip.Addr) netip.Addr { return prefixKey(ip, 64) }

// prefixKey is an IPv4 address, or the IPv6 /bits holding ip.
func prefixKey(ip netip.Addr, bits int) netip.Addr {
	ip = ip.Unmap()
	if ip.Is6() {
		p, _ := ip.WithZone("").Prefix(bits)
		return p.Addr()
	}
	return ip
}

// ipLimiter is a token bucket per source IP (an IPv6 /v6Bits). It tracks at most max IPs, so a flood of sources can't
// grow it without bound: past that, a new IP takes the place of one whose bucket is full again, else of an arbitrary
// one, so a flood of spoofed sources can't lock out the next real client either. A strict limiter, for sources that
// can't be spoofed, refuses the new IP instead, so nobody gets a fresh bucket by evicting their own.
type ipLimiter struct {
	mu     sync.Mutex
	r      rate.Limit
	burst  int
	max    int
	v6Bits int
	strict bool
	m      map[netip.Addr]*rate.Limiter
}

func newIPLimiter(perSecond float64, burst, max int) *ipLimiter {
	return &ipLimiter{r: rate.Limit(perSecond), burst: burst, max: max, v6Bits: 64, m: map[netip.Addr]*rate.Limiter{}}
}

func newStrictLimiter(perSecond float64, burst, max, v6Bits int) *ipLimiter {
	l := newIPLimiter(perSecond, burst, max)
	l.strict, l.v6Bits = true, v6Bits
	return l
}

func (l *ipLimiter) allow(ip netip.Addr, now time.Time) bool {
	ip = prefixKey(ip, l.v6Bits)
	l.mu.Lock()
	defer l.mu.Unlock()
	lim := l.m[ip]
	if lim == nil {
		if len(l.m) >= l.max && !l.evict(now) {
			return false
		}
		lim = rate.NewLimiter(l.r, l.burst)
		l.m[ip] = lim
	}
	return lim.AllowN(now, 1)
}

// evict makes room for one IP, looking at a few: false if a strict limiter found none whose bucket is full.
func (l *ipLimiter) evict(now time.Time) bool {
	var any netip.Addr
	n := 0
	for k, lim := range l.m {
		if lim.TokensAt(now) >= float64(l.burst) {
			delete(l.m, k)
			return true
		}
		any = k
		if n++; n == 64 {
			break
		}
	}
	if l.strict {
		return false
	}
	delete(l.m, any)
	return true
}

// tokens is what ip has left, without spending any.
func (l *ipLimiter) tokens(ip netip.Addr, now time.Time) float64 {
	l.mu.Lock()
	defer l.mu.Unlock()
	if lim := l.m[prefixKey(ip, l.v6Bits)]; lim != nil {
		return lim.TokensAt(now)
	}
	if len(l.m) >= l.max && l.strict {
		return 0
	}
	return float64(l.burst)
}

// missBudget is what lookups of unknown codes spend, so codes can't be guessed: a budget per IP, per IPv6 /48 (one
// customer's whole prefix), and from all IPs together. While any is spent, every lookup waits, known codes too, or
// the answers would still tell them apart.
type missBudget struct {
	perIP, per48 *ipLimiter
	global       *rate.Limiter
}

func newMissBudget() *missBudget {
	return &missBudget{perIP: newStrictLimiter(1.0/20, 30, 1<<16, 64), per48: newStrictLimiter(1.0/5, 120, 1<<16, 48),
		global: rate.NewLimiter(200, 2000)}
}

// open tells whether ip may look a code up now.
func (b *missBudget) open(ip netip.Addr, now time.Time) bool {
	return b.global.TokensAt(now) >= 1 && b.perIP.tokens(ip, now) >= 1 && (!ip.Unmap().Is6() || b.per48.tokens(ip, now) >= 1)
}

// miss spends what an unknown code costs.
func (b *missBudget) miss(ip netip.Addr, now time.Time) {
	b.global.AllowN(now, 1)
	b.perIP.allow(ip, now)
	if ip.Unmap().Is6() {
		b.per48.allow(ip, now)
	}
}

// sweep forgets the IPs whose bucket is full again: they would start afresh anyway.
func (l *ipLimiter) sweep(now time.Time) {
	l.mu.Lock()
	defer l.mu.Unlock()
	for ip, lim := range l.m {
		if lim.TokensAt(now) >= float64(l.burst) {
			delete(l.m, ip)
		}
	}
}

// connCounter caps the open connections per IP (an IPv6 /64), and per IPv6 /48 at max48.
type connCounter struct {
	mu    sync.Mutex
	max   int
	max48 int
	m     map[netip.Addr]int
}

func newConnCounter(max, max48 int) *connCounter {
	return &connCounter{max: max, max48: max48, m: map[netip.Addr]int{}}
}

// keys are ip's counts: its own, and its /48's for IPv6, whose key ends in 1 where a /64's ends in 0, in the same map.
func (c *connCounter) keys(ip netip.Addr) []netip.Addr {
	if ip = ip.Unmap(); ip.Is6() {
		return []netip.Addr{ipKey(ip), prefixKey(ip, 48).Next()}
	}
	return []netip.Addr{ip}
}

func (c *connCounter) acquire(ip netip.Addr) bool {
	keys := c.keys(ip)
	c.mu.Lock()
	defer c.mu.Unlock()
	if c.m[keys[0]] >= c.max || len(keys) > 1 && c.m[keys[1]] >= c.max48 {
		return false
	}
	for _, k := range keys {
		c.m[k]++
	}
	return true
}

func (c *connCounter) release(ip netip.Addr) {
	keys := c.keys(ip)
	c.mu.Lock()
	defer c.mu.Unlock()
	for _, k := range keys {
		if c.m[k]--; c.m[k] <= 0 {
			delete(c.m, k)
		}
	}
}

// capListener closes at once the connections past perIP from one IP but the trusted proxies'. At max in all, a new
// one takes the place of the oldest without a request under way (connState), so idle ones can't keep clients out.
type capListener struct {
	net.Listener
	perIP   *connCounter
	max     int
	trusted func(netip.Addr) bool
	mu      sync.Mutex
	n       int
	idle    map[net.Conn]time.Time
}

// connState is the http.Server's ConnState.
func (l *capListener) connState(c net.Conn, st http.ConnState) {
	l.mu.Lock()
	defer l.mu.Unlock()
	if l.idle == nil {
		l.idle = map[net.Conn]time.Time{}
	}
	if st == http.StateNew || st == http.StateIdle {
		l.idle[c] = time.Now()
	} else {
		delete(l.idle, c)
	}
}

// evict closes the oldest connection without a request under way, false if there is none.
func (l *capListener) evict() bool {
	l.mu.Lock()
	var oldest net.Conn
	var at time.Time
	for c, t := range l.idle {
		if oldest == nil || t.Before(at) {
			oldest, at = c, t
		}
	}
	delete(l.idle, oldest)
	l.mu.Unlock()
	if oldest == nil {
		return false
	}
	oldest.Close()
	return true
}

type cappedConn struct {
	net.Conn
	once    sync.Once
	release func()
}

func (c *cappedConn) Close() error {
	c.once.Do(c.release)
	return c.Conn.Close()
}

func (l *capListener) Accept() (net.Conn, error) {
	for {
		c, err := l.Listener.Accept()
		if err != nil {
			return nil, err
		}
		ap, _ := netip.ParseAddrPort(c.RemoteAddr().String())
		ip := ap.Addr().Unmap()
		perIP := !l.trusted(ip)
		ok := l.take()
		if !ok && l.evict() {
			ok = l.take()
		}
		if ok && perIP && !l.perIP.acquire(ip) {
			l.done(false, ip)
			ok = false
		}
		if !ok {
			c.Close()
			continue
		}
		return &cappedConn{Conn: c, release: func() { l.done(perIP, ip) }}, nil
	}
}

func (l *capListener) take() bool {
	l.mu.Lock()
	defer l.mu.Unlock()
	if l.n >= l.max {
		return false
	}
	l.n++
	return true
}

func (l *capListener) done(perIP bool, ip netip.Addr) {
	if perIP {
		l.perIP.release(ip)
	}
	l.mu.Lock()
	l.n--
	l.mu.Unlock()
}

func (l *capListener) open() int {
	l.mu.Lock()
	defer l.mu.Unlock()
	return l.n
}
