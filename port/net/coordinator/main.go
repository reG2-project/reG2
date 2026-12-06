// Command coordinator lists reG2 games, gives them join codes, checks whether players can reach
// them and introduces players to hosts their router keeps closed. See README.md.
package main

import (
	"context"
	"flag"
	"fmt"
	"log"
	"net"
	"net/http"
	"net/netip"
	"os"
	"os/signal"
	"strings"
	"syscall"
	"time"

	"golang.org/x/time/rate"
)

type config struct {
	UDP          string
	Probe        string
	HTTP         string
	RealIPHeader string
	TrustedProxy []netip.Prefix
	Heartbeat    time.Duration
	MaxConns     int
	MaxConnsIP   int
	Timeout      time.Duration // to read and answer an HTTP request
	Registry     registryConfig
}

type coordinator struct {
	udp  *udpServer
	http *http.Server
	ln   *capListener
	lims []*ipLimiter
}

func start(cfg config) (*coordinator, error) {
	// The ack gives the interval in whole seconds in one byte, and servers take 1 to 120.
	if cfg.Heartbeat < time.Second || cfg.Heartbeat > 120*time.Second || cfg.Heartbeat%time.Second != 0 {
		return nil, fmt.Errorf("heartbeat interval %v: whole seconds from 1s to 120s", cfg.Heartbeat)
	}
	if cfg.Registry.TTL <= cfg.Heartbeat {
		return nil, fmt.Errorf("ttl %v: longer than the heartbeat interval", cfg.Registry.TTL)
	}
	udpAddr, err := net.ResolveUDPAddr("udp", cfg.UDP)
	if err != nil {
		return nil, err
	}
	conn, err := net.ListenUDP("udp", udpAddr)
	if err != nil {
		return nil, err
	}
	probeAddr, err := net.ResolveUDPAddr("udp", cfg.Probe)
	if err != nil {
		conn.Close()
		return nil, err
	}
	probeConn, err := net.ListenUDP("udp", probeAddr)
	if err != nil {
		conn.Close()
		return nil, err
	}
	tcp, err := net.Listen("tcp", cfg.HTTP)
	if err != nil {
		conn.Close()
		probeConn.Close()
		return nil, err
	}

	reg := newRegistry(cfg.Registry)
	udpLim := newIPLimiter(10, 20, 1<<16)
	provenLim := newIPLimiter(10, 20, 1<<16)
	httpLim := newIPLimiter(5, 20, 1<<16)
	missLim := newIPLimiter(1.0/20, 30, 1<<16)
	misses := rate.NewLimiter(200, 2000)
	api := &httpAPI{reg: reg, lim: httpLim, realIPHeader: cfg.RealIPHeader, trusted: cfg.TrustedProxy,
		ipMisses: missLim, misses: misses}
	ln := &capListener{Listener: tcp, perIP: &connCounter{max: cfg.MaxConnsIP, m: map[netip.Addr]int{}},
		max: cfg.MaxConns, trusted: api.isTrusted}
	c := &coordinator{
		udp: &udpServer{reg: reg, lim: udpLim, proven: provenLim, cookies: newCookieJar(), conn: conn, probe: probeConn, interval: cfg.Heartbeat,
			ipMisses: missLim, misses: misses},
		http: &http.Server{Handler: api.handler(), ReadHeaderTimeout: 5 * time.Second, ReadTimeout: cfg.Timeout,
			WriteTimeout: cfg.Timeout, IdleTimeout: time.Minute},
		ln:   ln,
		lims: []*ipLimiter{udpLim, provenLim, httpLim, missLim},
	}
	go c.udp.serve()
	go c.udp.serveProbeReplies()
	go c.http.Serve(ln)
	return c, nil
}

// run expires listings and sends probes until ctx ends, then shuts everything down.
func (c *coordinator) run(ctx context.Context) {
	t := time.NewTicker(time.Second)
	defer t.Stop()
	lastSweep := time.Now()
	for {
		select {
		case <-ctx.Done():
			c.udp.conn.Close()
			c.udp.probe.Close()
			c.http.Close()
			c.udp.punches.summary()
			return
		case now := <-t.C:
			c.udp.tick(now)
			if now.Sub(lastSweep) >= time.Minute {
				for _, l := range c.lims {
					l.sweep(now)
				}
				c.udp.punches.summary()
				lastSweep = now
			}
		}
	}
}

func main() {
	cfg := config{Timeout: 10 * time.Second}
	flag.StringVar(&cfg.UDP, "udp", ":27900", "UDP address for heartbeats and punch requests")
	flag.StringVar(&cfg.Probe, "probe", ":0", "UDP address probes are sent from (another port, or better another IP)")
	flag.StringVar(&cfg.HTTP, "http", ":27900", "TCP address for the HTTP API")
	flag.StringVar(&cfg.RealIPHeader, "real-ip-header", "", "header holding the client IP behind a reverse proxy (X-Real-IP)")
	trusted := flag.String("trusted-proxy", "127.0.0.1/32,::1/128", "comma separated addresses or prefixes whose -real-ip-header is believed")
	flag.DurationVar(&cfg.Heartbeat, "heartbeat", 10*time.Second, "heartbeat interval asked of servers, whole seconds from 1s to 120s")
	flag.IntVar(&cfg.MaxConns, "max-conns", 2000, "HTTP connections in all")
	flag.IntVar(&cfg.MaxConnsIP, "max-conns-per-ip", 16, "HTTP connections per IP, but the trusted proxies'")
	flag.DurationVar(&cfg.Registry.TTL, "ttl", 35*time.Second, "a listing without a heartbeat for this long is dropped")
	flag.DurationVar(&cfg.Registry.ProbeInterval, "probe-interval", 30*time.Second, "time between probes of a listing")
	flag.IntVar(&cfg.Registry.MaxPerIP, "max-per-ip", 4, "listings per IP")
	flag.IntVar(&cfg.Registry.MaxListings, "max-listings", 5000, "listings in all")
	flag.Parse()
	for _, t := range strings.Split(*trusted, ",") {
		if t = strings.TrimSpace(t); t == "" {
			continue
		}
		p, err := netip.ParsePrefix(t)
		if err != nil {
			a, aerr := netip.ParseAddr(t)
			if aerr != nil {
				log.Fatalf("-trusted-proxy %s: %v", t, err)
			}
			p = netip.PrefixFrom(a, a.BitLen())
		}
		cfg.TrustedProxy = append(cfg.TrustedProxy, p)
	}

	c, err := start(cfg)
	if err != nil {
		log.Fatal(err)
	}
	log.Printf("coordinator: UDP %s, probes from %s, HTTP %s", c.udp.conn.LocalAddr(), c.udp.probe.LocalAddr(), c.ln.Addr())
	ctx, stop := signal.NotifyContext(context.Background(), os.Interrupt, syscall.SIGTERM)
	defer stop()
	c.run(ctx)
}
