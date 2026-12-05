package main

import (
	"context"
	"encoding/hex"
	"encoding/json"
	"net/http/httptest"
	"net/netip"
	"strings"
	"testing"
	"time"

	"github.com/coder/websocket"
	"github.com/coder/websocket/wsjson"
	"golang.org/x/time/rate"
)

func newTestAPI(t *testing.T) (*registry, *hub, string) {
	reg := newRegistry(testCfg)
	h := &hub{reg: reg, conns: &connCounter{max: 8, m: map[netip.Addr]int{}}, hosts: map[string]*hostConn{},
		maxPeers: 2, helloWait: time.Second, joinTimeout: time.Minute, msgRate: 20, msgBurst: 50}
	api := &httpAPI{reg: reg, hub: h, lim: newIPLimiter(100, 100, 100), misses: rate.NewLimiter(1, 3), writeTimeout: time.Second}
	srv := httptest.NewServer(api.handler())
	t.Cleanup(srv.Close)
	return reg, h, "ws" + strings.TrimPrefix(srv.URL, "http") + "/signal"
}

func dial(t *testing.T, url string, hello sigMsg) *websocket.Conn {
	c, _, err := websocket.Dial(context.Background(), url, nil)
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() { c.CloseNow() })
	if err := wsjson.Write(context.Background(), c, hello); err != nil {
		t.Fatal(err)
	}
	return c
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

	j2 := dial(t, url, sigMsg{Type: "join", Code: a.Code})
	expect(t, j2, "ready")
	j3 := dial(t, url, sigMsg{Type: "join", Code: a.Code})
	expect(t, j3, "ready")
	j4 := dial(t, url, sigMsg{Type: "join", Code: a.Code})
	expect(t, j4, "error")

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
