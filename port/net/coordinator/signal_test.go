package main

import (
	"context"
	"encoding/hex"
	"encoding/json"
	"fmt"
	"net"
	"net/http"
	"net/http/httptest"
	"net/netip"
	"strings"
	"syscall"
	"testing"
	"time"

	"github.com/coder/websocket"
	"github.com/coder/websocket/wsjson"
	"golang.org/x/time/rate"
)

func newTestAPI(t *testing.T, opts ...func(*hub)) (*registry, *hub, string) {
	reg := newRegistry(testCfg)
	h := &hub{reg: reg, conns: &connCounter{max: 8, m: map[netip.Addr]int{}}, slots: make(chan struct{}, 8),
		hosts: map[string]*hostConn{}, maxPeers: 3, maxPeersIP: 2, helloWait: time.Second, joinTimeout: time.Minute,
		msgRate: 20, msgBurst: 50, maxQueued: 64 << 10, writeTimeout: time.Second}
	for _, o := range opts {
		o(h)
	}
	api := &httpAPI{reg: reg, hub: h, lim: newIPLimiter(1000, 1000, 100), ipMisses: newIPLimiter(0.001, 3, 100),
		misses:       rate.NewLimiter(0.001, 4),
		writeTimeout: time.Second, realIPHeader: "X-Real-IP", trusted: []netip.Prefix{netip.MustParsePrefix("127.0.0.0/8")}}
	srv := httptest.NewServer(api.handler())
	t.Cleanup(srv.Close)
	return reg, h, "ws" + strings.TrimPrefix(srv.URL, "http") + "/signal"
}

// dialFrom connects as client IP ip (through the trusted proxy's header), "" for the loopback's own.
func dialFrom(t *testing.T, url, ip string, hello *sigMsg, opts *websocket.DialOptions) *websocket.Conn {
	if opts == nil {
		opts = &websocket.DialOptions{}
	}
	if ip != "" {
		opts.HTTPHeader = http.Header{"X-Real-IP": {ip}}
	}
	c, _, err := websocket.Dial(context.Background(), url, opts)
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() { c.CloseNow() })
	if hello != nil {
		if err := wsjson.Write(context.Background(), c, *hello); err != nil {
			t.Fatal(err)
		}
	}
	return c
}

func dial(t *testing.T, url string, hello sigMsg) *websocket.Conn {
	return dialFrom(t, url, "", &hello, nil)
}

func expect(t *testing.T, c *websocket.Conn, typ string) sigMsg {
	t.Helper()
	ctx, cancel := context.WithTimeout(context.Background(), 2*time.Second)
	defer cancel()
	var m sigMsg
	if err := wsjson.Read(ctx, c, &m); err != nil {
		t.Fatalf("waiting for %s: %v", typ, err)
	}
	if m.Type != typ {
		t.Fatalf("got %+v, want %s", m, typ)
	}
	return m
}

func TestSignalling(t *testing.T) {
	reg, _, url := newTestAPI(t)
	a, _, _ := reg.heartbeat(netip.MustParseAddrPort("203.0.113.5:27920"), heartbeat{Name: "g", Max: 6}, time.Now())
	token := hex.EncodeToString(a.Token[:])

	bad := dial(t, url, sigMsg{Type: "host", Code: a.Code, Token: "0000000000000000"})
	expect(t, bad, "error")
	lost := dial(t, url, sigMsg{Type: "join", Code: "ZZZZZZ"})
	expect(t, lost, "error")

	host := dial(t, url, sigMsg{Type: "host", Code: a.Code, Token: token})
	expect(t, host, "ready")
	joiner := dial(t, url, sigMsg{Type: "join", Code: a.Code})
	expect(t, joiner, "ready")

	wsjson.Write(context.Background(), joiner, sigMsg{Type: "offer", Data: json.RawMessage(`{"sdp":"v=0"}`)})
	m := expect(t, host, "offer")
	if m.Peer != "1" || string(m.Data) != `{"sdp":"v=0"}` {
		t.Fatalf("offer forwarded as %+v", m)
	}
	wsjson.Write(context.Background(), joiner, sigMsg{Type: "candidate", Data: json.RawMessage(`"c1"`)})
	if m := expect(t, host, "candidate"); m.Peer != "1" || string(m.Data) != `"c1"` {
		t.Fatalf("candidate forwarded as %+v", m)
	}
	wsjson.Write(context.Background(), host, sigMsg{Type: "answer", Peer: "1", Data: json.RawMessage(`{"sdp":"v=1"}`)})
	if m := expect(t, joiner, "answer"); m.Peer != "" || string(m.Data) != `{"sdp":"v=1"}` {
		t.Fatalf("answer forwarded as %+v", m)
	}
	wsjson.Write(context.Background(), host, sigMsg{Type: "answer", Peer: "9"})
	expect(t, host, "error")

	joiner.Close(websocket.StatusNormalClosure, "")
	if m := expect(t, host, "leave"); m.Peer != "1" {
		t.Fatalf("leave %+v", m)
	}

	join := sigMsg{Type: "join", Code: a.Code}
	j2 := dialFrom(t, url, "198.51.100.1", &join, nil)
	expect(t, j2, "ready")
	expect(t, dialFrom(t, url, "198.51.100.1", &join, nil), "ready")
	expect(t, dialFrom(t, url, "198.51.100.1", &join, nil), "error")
	expect(t, dialFrom(t, url, "198.51.100.2", &join, nil), "ready")
	if m := expect(t, dialFrom(t, url, "198.51.100.3", &join, nil), "error"); m.Error != "too many players joining" {
		t.Fatalf("%+v", m)
	}

	host.Close(websocket.StatusNormalClosure, "")
	if m := expect(t, j2, "error"); m.Error != "host left" {
		t.Fatalf("%+v", m)
	}
}

func TestSignallingExpiry(t *testing.T) {
	reg, h, url := newTestAPI(t)
	now := time.Now()
	a, _, _ := reg.heartbeat(netip.MustParseAddrPort("203.0.113.5:27920"), heartbeat{Name: "g", Max: 6}, now)
	host := dial(t, url, sigMsg{Type: "host", Code: a.Code, Token: hex.EncodeToString(a.Token[:])})
	expect(t, host, "ready")
	exp, _ := reg.tick(now.Add(time.Hour))
	h.closeCodes(exp)
	if m := expect(t, host, "error"); m.Error != "listing expired" {
		t.Fatalf("%+v", m)
	}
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

func TestSignallingGlobalCap(t *testing.T) {
	_, _, url := newTestAPI(t, func(h *hub) { h.helloWait = time.Minute })
	for i := 0; i < 8; i++ {
		dialFrom(t, url, fmt.Sprintf("2001:db8:%d::1", i), nil, nil)
	}
	time.Sleep(100 * time.Millisecond)
	if m := expect(t, dialFrom(t, url, "2001:db8:99::1", nil, nil), "error"); m.Error != "too many connections" {
		t.Fatalf("%+v", m)
	}
}

// A joiner that doesn't read is dropped once its queue fills, and meanwhile the host's answers to other joiners
// still go out at once.
func TestSlowJoiner(t *testing.T) {
	reg, _, url := newTestAPI(t, func(h *hub) { h.msgRate, h.msgBurst = 10000, 10000 })
	a, _, _ := reg.heartbeat(netip.MustParseAddrPort("203.0.113.5:27920"), heartbeat{Name: "g", Max: 6}, time.Now())
	host := dial(t, url, sigMsg{Type: "host", Code: a.Code, Token: hex.EncodeToString(a.Token[:])})
	expect(t, host, "ready")

	small := &http.Client{Transport: &http.Transport{DialContext: (&net.Dialer{Control: func(_, _ string, rc syscall.RawConn) error {
		return rc.Control(func(fd uintptr) { syscall.SetsockoptInt(int(fd), syscall.SOL_SOCKET, syscall.SO_RCVBUF, 4096) })
	}}).DialContext}}
	join := sigMsg{Type: "join", Code: a.Code}
	slow := dialFrom(t, url, "198.51.100.1", &join, &websocket.DialOptions{HTTPClient: small})
	slow.SetReadLimit(-1)
	expect(t, slow, "ready")
	wsjson.Write(context.Background(), slow, sigMsg{Type: "offer"})
	expect(t, host, "offer")
	fast := dialFrom(t, url, "198.51.100.2", &join, nil)
	expect(t, fast, "ready")
	wsjson.Write(context.Background(), fast, sigMsg{Type: "offer"})
	expect(t, host, "offer")

	got := make(chan sigMsg, 100)
	go func() {
		for {
			var m sigMsg
			if wsjson.Read(context.Background(), host, &m) != nil {
				return
			}
			got <- m
		}
	}()
	big := json.RawMessage(`"` + strings.Repeat("x", 12<<10) + `"`)
	left := false
	for i := 0; i < 2000 && !left; i++ {
		wsjson.Write(context.Background(), host, sigMsg{Type: "candidate", Peer: "1", Data: big})
		select {
		case m := <-got:
			left = m.Type == "leave" && m.Peer == "1"
		default:
		}
	}
	if !left {
		t.Fatal("slow joiner kept")
	}
	start := time.Now()
	wsjson.Write(context.Background(), host, sigMsg{Type: "answer", Peer: "2", Data: json.RawMessage(`"a"`)})
	expect(t, fast, "answer")
	if d := time.Since(start); d > time.Second {
		t.Fatalf("answer to the other joiner took %v", d)
	}
}
