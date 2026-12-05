package main

import (
	"net"
	"net/netip"
	"sync"
	"time"

	"golang.org/x/time/rate"
)

// ipKey is what the per-IP limits count: an IPv4 address, or an IPv6 /64, which one host often gets whole.
func ipKey(ip netip.Addr) netip.Addr {
	ip = ip.Unmap()
	if ip.Is6() {
		p, _ := ip.WithZone("").Prefix(64)
		return p.Addr()
	}
	return ip
}

// ipLimiter is a token bucket per source IP. It tracks at most max IPs, so a flood of spoofed
// sources can't grow it without bound: past that, a new IP evicts an arbitrary one, so the flood can't lock out
// the next real client either.
type ipLimiter struct {
	mu    sync.Mutex
	r     rate.Limit
	burst int
	max   int
	m     map[netip.Addr]*rate.Limiter
}

func newIPLimiter(perSecond float64, burst, max int) *ipLimiter {
	return &ipLimiter{r: rate.Limit(perSecond), burst: burst, max: max, m: map[netip.Addr]*rate.Limiter{}}
}

func (l *ipLimiter) allow(ip netip.Addr, now time.Time) bool {
	ip = ipKey(ip)
	l.mu.Lock()
	defer l.mu.Unlock()
	lim := l.m[ip]
	if lim == nil {
		for k := range l.m {
			if len(l.m) < l.max {
				break
			}
			delete(l.m, k)
		}
		lim = rate.NewLimiter(l.r, l.burst)
		l.m[ip] = lim
	}
	return lim.AllowN(now, 1)
}

// tokens is what ip has left, without spending any.
func (l *ipLimiter) tokens(ip netip.Addr, now time.Time) float64 {
	l.mu.Lock()
	defer l.mu.Unlock()
	if lim := l.m[ipKey(ip)]; lim != nil {
		return lim.TokensAt(now)
	}
	return float64(l.burst)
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

// connCounter caps the open connections per IP.
type connCounter struct {
	mu  sync.Mutex
	max int
	m   map[netip.Addr]int
}

func (c *connCounter) acquire(ip netip.Addr) bool {
	ip = ipKey(ip)
	c.mu.Lock()
	defer c.mu.Unlock()
	if c.m[ip] >= c.max {
		return false
	}
	c.m[ip]++
	return true
}

func (c *connCounter) release(ip netip.Addr) {
	ip = ipKey(ip)
	c.mu.Lock()
	defer c.mu.Unlock()
	if c.m[ip]--; c.m[ip] <= 0 {
		delete(c.m, ip)
	}
}

// capListener closes at once the connections past max in all, or past perIP from one IP but the trusted proxies'.
type capListener struct {
	net.Listener
	perIP   *connCounter
	max     int
	trusted func(netip.Addr) bool
	mu      sync.Mutex
	n       int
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
		l.mu.Lock()
		ok := l.n < l.max
		if ok {
			l.n++
		}
		l.mu.Unlock()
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
