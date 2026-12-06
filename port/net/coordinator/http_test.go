package main

import (
	"context"
	"fmt"
	"io"
	"net"
	"net/http"
	"net/http/httptest"
	"net/netip"
	"strings"
	"syscall"
	"testing"
	"time"

	"golang.org/x/time/rate"
)

func startTest(t *testing.T, cfg config) *coordinator {
	c, err := start(cfg)
	if err != nil {
		t.Fatal(err)
	}
	ctx, cancel := context.WithCancel(context.Background())
	t.Cleanup(cancel)
	go c.run(ctx)
	return c
}

func newTestAPI(t *testing.T) (*registry, string) {
	reg := newRegistry(testCfg)
	api := &httpAPI{reg: reg, lim: newIPLimiter(1000, 1000, 100), misses: &missBudget{perIP: newStrictLimiter(0.001, 3, 100, 64),
		per48: newStrictLimiter(0.001, 5, 100, 48), global: rate.NewLimiter(0.001, 7)}, realIPHeader: "X-Real-IP", trusted: []netip.Prefix{netip.MustParsePrefix("127.0.0.0/8")}}
	srv := httptest.NewServer(api.handler())
	t.Cleanup(srv.Close)
	return reg, srv.URL
}

func TestRealIPHeader(t *testing.T) {
	a := &httpAPI{realIPHeader: "X-Real-IP", trusted: []netip.Prefix{netip.MustParsePrefix("127.0.0.1/32")}}
	r := httptest.NewRequest("GET", "/servers", nil)
	r.Header.Set("X-Real-IP", "198.51.100.7")
	r.RemoteAddr = "127.0.0.1:5000"
	if got := a.clientIP(r); got.String() != "198.51.100.7" {
		t.Fatalf("behind the proxy: %v", got)
	}
	r.RemoteAddr = "203.0.113.9:5000"
	if got := a.clientIP(r); got.String() != "203.0.113.9" {
		t.Fatalf("header from an untrusted address believed: %v", got)
	}
}

func waitOpen(t *testing.T, l *capListener, want int, within time.Duration) {
	t.Helper()
	for end := time.Now().Add(within); time.Now().Before(end); time.Sleep(20 * time.Millisecond) {
		if l.open() == want {
			return
		}
	}
	t.Fatalf("%d connections open, want %d", l.open(), want)
}

// A client that asks for a big list and never reads must lose its connection once the write deadline passes.
func TestSlowReader(t *testing.T) {
	cfg := testConfig()
	cfg.Timeout = 300 * time.Millisecond
	cfg.Registry.MaxListings, cfg.Registry.MaxPerIP = 30000, 30000
	c := startTest(t, cfg)
	name := strings.Repeat("n", maxName)
	for i := 0; i < 30000; i++ {
		addr := netip.AddrPortFrom(netip.AddrFrom4([4]byte{10, 0, byte(i >> 8), byte(i)}), uint16(i))
		c.udp.reg.heartbeat(addr, heartbeat{Name: name, Map: strings.Repeat("m", maxMap), Build: strings.Repeat("b", maxBuild)}, time.Now())
	}
	d := net.Dialer{Control: func(_, _ string, rc syscall.RawConn) error {
		return rc.Control(func(fd uintptr) { syscall.SetsockoptInt(int(fd), syscall.SOL_SOCKET, syscall.SO_RCVBUF, 4096) })
	}}
	conn, err := d.Dial("tcp", c.ln.Addr().String())
	if err != nil {
		t.Fatal(err)
	}
	defer conn.Close()
	fmt.Fprintf(conn, "GET /servers HTTP/1.1\r\nHost: x\r\n\r\n")
	waitOpen(t, c.ln, 1, time.Second)
	waitOpen(t, c.ln, 0, 3*time.Second)
}

func TestConnCaps(t *testing.T) {
	cfg := testConfig()
	cfg.MaxConns, cfg.MaxConnsIP = 3, 2
	c := startTest(t, cfg)
	dial := func() net.Conn {
		conn, err := net.Dial("tcp", c.ln.Addr().String())
		if err != nil {
			t.Fatal(err)
		}
		t.Cleanup(func() { conn.Close() })
		return conn
	}
	closed := func(conn net.Conn) bool {
		conn.SetReadDeadline(time.Now().Add(300 * time.Millisecond))
		_, err := conn.Read(make([]byte, 1))
		return err == io.EOF
	}
	a, b := dial(), dial()
	waitOpen(t, c.ln, 2, time.Second)
	if third := dial(); !closed(third) {
		t.Fatal("connection past the per-IP cap kept")
	}
	if closed(a) || closed(b) {
		t.Fatal("connections under the cap closed")
	}
	a.Close()
	waitOpen(t, c.ln, 1, time.Second)
	if closed(dial()) {
		t.Fatal("closing a connection didn't free its slot")
	}

	cfg.TrustedProxy = []netip.Prefix{netip.MustParsePrefix("127.0.0.0/8")}
	c = startTest(t, cfg)
	d1, d2, d3 := dial(), dial(), dial()
	if closed(d1) || closed(d2) || closed(d3) {
		t.Fatal("proxy connections held to the per-IP cap")
	}
	d4 := dial()
	if closed(d4) || !closed(d1) || closed(d2) {
		t.Fatal("a connection past the total cap didn't take the oldest idle one's place")
	}
	waitOpen(t, c.ln, 3, time.Second)
	go d2.Write([]byte("GET /servers HTTP/1.1\r\nHost: x\r\n\r\n"))
	time.Sleep(100 * time.Millisecond)
	d5 := dial()
	if closed(d5) || !closed(d3) {
		t.Fatal("an idle connection outlived a newer one at the cap")
	}
}

func TestListCache(t *testing.T) {
	reg := newRegistry(testCfg)
	a := &httpAPI{reg: reg}
	now := time.Unix(1000, 0)
	if string(a.listJSON(now)) != "[]\n" {
		t.Fatal("empty list")
	}
	reg.heartbeat(netip.MustParseAddrPort("203.0.113.5:1"), heartbeat{Name: "g", Max: 6}, now)
	if string(a.listJSON(now.Add(500*time.Millisecond))) != "[]\n" {
		t.Fatal("list made again within the second")
	}
	if !strings.Contains(string(a.listJSON(now.Add(time.Second))), `"name":"g"`) {
		t.Fatal("list not made again after a second")
	}
}

// Unknown codes spend a budget per IP: past it, that IP waits for known codes too, and other IPs don't. Past the
// global ceiling, unknown codes wait and known ones are still answered.
func TestCodeGuessing(t *testing.T) {
	reg, base := newTestAPI(t)
	a, _, _ := reg.heartbeat(netip.MustParseAddrPort("203.0.113.5:1"), heartbeat{Name: "g", Max: 6, Flags: flagUnlisted}, time.Now())
	status := func(ip, code string) int {
		req, _ := http.NewRequest("GET", base+"/code/"+code, nil)
		req.Header.Set("X-Real-IP", ip)
		resp, err := http.DefaultClient.Do(req)
		if err != nil {
			t.Fatal(err)
		}
		resp.Body.Close()
		return resp.StatusCode
	}
	if status("198.51.100.1", a.Code) != http.StatusOK {
		t.Fatal("known code not found")
	}
	for i := 0; i < 3; i++ {
		if s := status("2001:db8::1", "ZZZZZ"+string(codeAlphabet[i])); s != http.StatusNotFound {
			t.Fatalf("unknown code: %d", s)
		}
	}
	if status("2001:db8::2", "ZZZZZZ") != http.StatusTooManyRequests || status("2001:db8::3", a.Code) != http.StatusTooManyRequests {
		t.Fatal("lookups answered to a /64 past its budget")
	}
	// Another /64 of the same /48: the /48's budget (5) is what is left
	if status("2001:db8:0:1::1", "ZZZZZX") != http.StatusNotFound || status("2001:db8:0:1::1", "ZZZZZW") != http.StatusNotFound {
		t.Fatal("a fresh /64 refused before its /48's budget is spent")
	}
	if status("2001:db8:0:1::1", "ZZZZZV") != http.StatusTooManyRequests || status("2001:db8:0:2::1", a.Code) != http.StatusTooManyRequests {
		t.Fatal("lookups answered to a /48 past its budget")
	}
	if status("198.51.100.1", a.Code) != http.StatusOK || status("198.51.100.1", "ZZZZZZ") != http.StatusNotFound {
		t.Fatal("another IP held up by one past its budget")
	}
	if status("198.51.100.2", "ZZZZZY") != http.StatusNotFound {
		t.Fatal("the global ceiling's last unknown code refused")
	}
	// The global ceiling spent: every lookup waits, or a known code would still stand out
	if status("198.51.100.3", "ZZZZZU") != http.StatusTooManyRequests || status("198.51.100.3", a.Code) != http.StatusTooManyRequests {
		t.Fatal("lookups answered past the global ceiling")
	}
	if status("198.51.100.4", "bad") != http.StatusNotFound {
		t.Fatal("malformed code not refused")
	}
}
