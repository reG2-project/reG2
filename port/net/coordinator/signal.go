package main

import (
	"context"
	"encoding/hex"
	"encoding/json"
	"net/netip"
	"strconv"
	"sync"
	"time"

	"github.com/coder/websocket"
	"github.com/coder/websocket/wsjson"
	"golang.org/x/time/rate"
)

// sigMsg is every signalling message; Data (an SDP or an ICE candidate) is forwarded untouched.
type sigMsg struct {
	Type  string          `json:"type"`
	Code  string          `json:"code,omitempty"`
	Token string          `json:"token,omitempty"`
	Peer  string          `json:"peer,omitempty"`
	Data  json.RawMessage `json:"data,omitempty"`
	Error string          `json:"error,omitempty"`
}

type hostConn struct {
	c     *websocket.Conn
	peers map[string]*websocket.Conn
	next  int
}

type hub struct {
	reg         *registry
	conns       *connCounter
	mu          sync.Mutex
	hosts       map[string]*hostConn
	maxPeers    int
	helloWait   time.Duration
	joinTimeout time.Duration
	msgRate     rate.Limit
	msgBurst    int
}

const maxSigMsg = 16 << 10

func send(c *websocket.Conn, m sigMsg) error {
	ctx, cancel := context.WithTimeout(context.Background(), 5*time.Second)
	defer cancel()
	return wsjson.Write(ctx, c, m)
}

func fail(c *websocket.Conn, why string) {
	send(c, sigMsg{Type: "error", Error: why})
	c.Close(websocket.StatusPolicyViolation, why)
}

func (h *hub) serve(c *websocket.Conn, ip netip.Addr) {
	if !h.conns.acquire(ip) {
		fail(c, "too many connections")
		return
	}
	defer h.conns.release(ip)
	c.SetReadLimit(maxSigMsg)
	ctx, cancel := context.WithTimeout(context.Background(), h.helloWait)
	var m sigMsg
	err := wsjson.Read(ctx, c, &m)
	cancel()
	switch {
	case err != nil:
		c.Close(websocket.StatusPolicyViolation, "no hello")
	case m.Type == "host":
		h.runHost(c, m)
	case m.Type == "join":
		h.runJoin(c, m)
	default:
		fail(c, "expected host or join")
	}
}

// read returns the next message, or false once the peer is gone or sends too fast.
func (h *hub) read(ctx context.Context, c *websocket.Conn, lim *rate.Limiter) (sigMsg, bool) {
	var m sigMsg
	if err := wsjson.Read(ctx, c, &m); err != nil {
		return m, false
	}
	if !lim.Allow() {
		fail(c, "too many messages")
		return m, false
	}
	return m, true
}

func (h *hub) runHost(c *websocket.Conn, hello sigMsg) {
	token, err := hex.DecodeString(hello.Token)
	if err != nil || len(token) != 8 || !h.reg.hostAllowed(hello.Code, [8]byte(token)) {
		fail(c, "unknown code or token")
		return
	}
	hc := &hostConn{c: c, peers: map[string]*websocket.Conn{}}
	h.mu.Lock()
	old := h.hosts[hello.Code]
	h.hosts[hello.Code] = hc
	h.mu.Unlock()
	if old != nil {
		fail(old.c, "replaced by a new host connection")
	}
	send(c, sigMsg{Type: "ready", Code: hello.Code})

	lim := rate.NewLimiter(h.msgRate, h.msgBurst)
	for {
		m, ok := h.read(context.Background(), c, lim)
		if !ok {
			break
		}
		h.mu.Lock()
		peer := hc.peers[m.Peer]
		h.mu.Unlock()
		if (m.Type != "answer" && m.Type != "candidate") || peer == nil {
			send(c, sigMsg{Type: "error", Peer: m.Peer, Error: "expected answer or candidate for a joining peer"})
			continue
		}
		send(peer, sigMsg{Type: m.Type, Data: m.Data})
	}

	h.mu.Lock()
	if h.hosts[hello.Code] == hc {
		delete(h.hosts, hello.Code)
	}
	peers := hc.peers
	hc.peers = map[string]*websocket.Conn{}
	h.mu.Unlock()
	for _, p := range peers {
		fail(p, "host left")
	}
	c.CloseNow()
}

func (h *hub) runJoin(c *websocket.Conn, hello sigMsg) {
	h.mu.Lock()
	hc := h.hosts[hello.Code]
	full := hc != nil && len(hc.peers) >= h.maxPeers
	var id string
	if hc != nil && !full {
		hc.next++
		id = strconv.Itoa(hc.next)
		hc.peers[id] = c
	}
	h.mu.Unlock()
	if hc == nil {
		fail(c, "no host connected for this code")
		return
	}
	if full {
		fail(c, "too many players joining")
		return
	}
	send(c, sigMsg{Type: "ready", Code: hello.Code})

	ctx, cancel := context.WithTimeout(context.Background(), h.joinTimeout)
	defer cancel()
	lim := rate.NewLimiter(h.msgRate, h.msgBurst)
	for {
		m, ok := h.read(ctx, c, lim)
		if !ok {
			break
		}
		if m.Type != "offer" && m.Type != "candidate" {
			send(c, sigMsg{Type: "error", Error: "expected offer or candidate"})
			continue
		}
		if send(hc.c, sigMsg{Type: m.Type, Peer: id, Data: m.Data}) != nil {
			break
		}
	}

	h.mu.Lock()
	_, stillThere := hc.peers[id]
	delete(hc.peers, id)
	h.mu.Unlock()
	if stillThere {
		send(hc.c, sigMsg{Type: "leave", Peer: id})
	}
	c.CloseNow()
}

// closeCodes ends the host connections of listings that expired.
func (h *hub) closeCodes(codes []string) {
	for _, code := range codes {
		h.mu.Lock()
		hc := h.hosts[code]
		h.mu.Unlock()
		if hc != nil {
			fail(hc.c, "listing expired")
		}
	}
}
