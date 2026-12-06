// Command coordinator lists reG2 games, gives them join codes, checks whether players can reach
// them and introduces players to hosts their router keeps closed. See README.md.
package main

import (
	"context"
	"crypto/rand"
	"errors"
	"flag"
	"fmt"
	"io/fs"
	"log"
	"net"
	"net/http"
	"net/netip"
	"os"
	"os/signal"
	"strings"
	"syscall"
	"time"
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
	PunchEvery   time.Duration // one punch-to per joiner IP and code this often, 2 s if 0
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

	if cfg.PunchEvery == 0 {
		cfg.PunchEvery = 2 * time.Second
	}
	reg := newRegistry(cfg.Registry)
	udpLim := newIPLimiter(10, 20, 1<<16)
	provenLim := newStrictLimiter(10, 20, 1<<16, 64)
	httpLim := newStrictLimiter(5, 20, 1<<16, 64)
	misses := newMissBudget()
	api := &httpAPI{reg: reg, lim: httpLim, realIPHeader: cfg.RealIPHeader, trusted: cfg.TrustedProxy,
		misses: misses}
	ln := &capListener{Listener: tcp, perIP: newConnCounter(cfg.MaxConnsIP, 4*cfg.MaxConnsIP),
		max: cfg.MaxConns, trusted: api.isTrusted}
	c := &coordinator{
		udp: &udpServer{reg: reg, lim: udpLim, proven: provenLim, cookies: newCookieJar(), conn: conn, probe: probeConn, interval: cfg.Heartbeat,
			misses: misses, lastPunch: map[punchKey]time.Time{}, punchEvery: cfg.PunchEvery},
		http: &http.Server{Handler: api.handler(), ReadHeaderTimeout: 3 * time.Second, ReadTimeout: cfg.Timeout,
			WriteTimeout: cfg.Timeout, IdleTimeout: 15 * time.Second, ConnState: ln.connState},
		ln:   ln,
		lims: []*ipLimiter{udpLim, provenLim, httpLim, misses.perIP, misses.per48},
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

// loadKey reads the key at path, or makes it there when there is none yet; without a path, a key for this run only.
func loadKey(path string, key *[32]byte) error {
	if path == "" {
		rand.Read(key[:])
		return nil
	}
	b, err := os.ReadFile(path)
	if errors.Is(err, fs.ErrNotExist) {
		rand.Read(key[:])
		f, err := os.OpenFile(path, os.O_WRONLY|os.O_CREATE|os.O_EXCL, 0o600)
		if err != nil {
			return err
		}
		if _, err := f.Write(key[:]); err != nil {
			f.Close()
			return err
		}
		return f.Close()
	}
	if err != nil {
		return err
	}
	if len(b) != len(key) {
		return fmt.Errorf("%s: %d bytes, want %d", path, len(b), len(key))
	}
	copy(key[:], b)
	return nil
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
	keyFile := flag.String("key-file", "", "the key of the codes' proofs, made at the first start; none: a new one each start")
	denyFile := flag.String("deny", "", "IP prefixes and name words to refuse listings of, one per line, read again on SIGHUP")
	flag.Parse()
	log.SetFlags(0) // journald stamps the lines
	if err := loadKey(*keyFile, &cfg.Registry.CodeKey); err != nil {
		log.Fatalf("-key-file: %v", err)
	}
	log.SetOutput(newLogWriter(os.Stderr, 1024))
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
	if *denyFile != "" {
		d, err := loadDeny(*denyFile)
		if err != nil {
			log.Fatalf("-deny: %v", err)
		}
		c.udp.reg.setDeny(d)
		hup := make(chan os.Signal, 1)
		signal.Notify(hup, syscall.SIGHUP)
		go func() {
			for range hup {
				if d, err := loadDeny(*denyFile); err != nil {
					log.Printf("-deny: %v, the last list kept", err)
				} else {
					c.udp.reg.setDeny(d)
					log.Printf("-deny: %d prefixes, %d words", len(d.prefixes), len(d.words))
				}
			}
		}()
	}
	log.Printf("coordinator: UDP %s, probes from %s, HTTP %s", c.udp.conn.LocalAddr(), c.udp.probe.LocalAddr(), c.ln.Addr())
	ctx, stop := signal.NotifyContext(context.Background(), os.Interrupt, syscall.SIGTERM)
	defer stop()
	c.run(ctx)
}
