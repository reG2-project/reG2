package main

import (
	"context"
	"encoding/hex"
	"encoding/json"
	"net/netip"
	"strconv"
	"sync"
	"sync/atomic"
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
	p     *peer
	peers map[string]*peer
	perIP map[netip.Addr]int // joiners
	next  int
}

type hub struct {
	reg          *registry
	conns        *connCounter
	slots        chan struct{} // one per WebSocket, in all
	mu           sync.Mutex
	hosts        map[string]*hostConn
	maxPeers     int
	maxPeersIP   int // joiners of one host from one IP
	helloWait    time.Duration
	joinTimeout  time.Duration
	msgRate      rate.Limit
	msgBurst     int
	maxQueued    int64 // bytes waiting to go to one peer, past which it is dropped as too slow
	writeTimeout time.Duration
}

const maxSigMsg = 16 << 10

func send(c *websocket.Conn, m sigMsg, timeout time.Duration) error {
	ctx, cancel := context.WithTimeout(context.Background(), timeout)
	defer cancel()
	return wsjson.Write(ctx, c, m)
}

func fail(c *websocket.Conn, why string) {
	send(c, sigMsg{Type: "error", Error: why}, 5*time.Second)
	c.Close(websocket.StatusPolicyViolation, why)
}

// peer is a WebSocket that other connections' goroutines send to: through a queue its own goroutine writes, so a
// peer that doesn't read stalls no one else and is dropped once its queue is full.
type peer struct {
	c      *websocket.Conn
	out    chan outMsg
	queued atomic.Int64
	max    int64
	done   chan struct{}
}

type outMsg struct {
	m     sigMsg
	size  int64
	close bool
}

func (h *hub) newPeer(c *websocket.Conn) *peer {
	p := &peer{c: c, out: make(chan outMsg, 64), max: h.maxQueued, done: make(chan struct{})}
	go p.write(h.writeTimeout)
	return p
}

func (p *peer) send(m sigMsg)   { p.push(outMsg{m: m}) }
func (p *peer) fail(why string) { p.push(outMsg{m: sigMsg{Type: "error", Error: why}, close: true}) }

func (p *peer) push(o outMsg) {
	o.size = int64(len(o.m.Data)+len(o.m.Error)) + 128
	if p.queued.Add(o.size) > p.max {
		p.c.CloseNow()
		return
	}
	select {
	case p.out <- o:
	default:
		p.c.CloseNow()
	}
}

func (p *peer) write(timeout time.Duration) {
	for {
		select {
		case o := <-p.out:
			p.queued.Add(-o.size)
			if o.close {
				fail(p.c, o.m.Error)
				return
			}
			if send(p.c, o.m, timeout) != nil {
				p.c.CloseNow()
				return
			}
		case <-p.done:
			return
		}
	}
}

// stop ends the writer once the peer's own goroutine is done with it.
func (p *peer) stop() {
	close(p.done)
	p.c.CloseNow()
}

func (h *hub) serve(c *websocket.Conn, ip netip.Addr) {
	select {
	case h.slots <- struct{}{}:
		defer func() { <-h.slots }()
	default:
		fail(c, "too many connections")
		return
	}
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
		h.runJoin(c, m, ipKey(ip))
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
	p := h.newPeer(c)
	defer p.stop()
	hc := &hostConn{p: p, peers: map[string]*peer{}, perIP: map[netip.Addr]int{}}
	h.mu.Lock()
	old := h.hosts[hello.Code]
	h.hosts[hello.Code] = hc
	h.mu.Unlock()
	if old != nil {
		old.p.fail("replaced by a new host connection")
	}
	p.send(sigMsg{Type: "ready", Code: hello.Code})

	lim := rate.NewLimiter(h.msgRate, h.msgBurst)
	for {
		m, ok := h.read(context.Background(), c, lim)
		if !ok {
			break
		}
		h.mu.Lock()
		joiner := hc.peers[m.Peer]
		h.mu.Unlock()
		if (m.Type != "answer" && m.Type != "candidate") || joiner == nil {
			p.send(sigMsg{Type: "error", Peer: m.Peer, Error: "expected answer or candidate for a joining peer"})
			continue
		}
		joiner.send(sigMsg{Type: m.Type, Data: m.Data})
	}

	h.mu.Lock()
	if h.hosts[hello.Code] == hc {
		delete(h.hosts, hello.Code)
	}
	peers := hc.peers
	hc.peers = map[string]*peer{}
	h.mu.Unlock()
	for _, j := range peers {
		j.fail("host left")
	}
}

func (h *hub) runJoin(c *websocket.Conn, hello sigMsg, ip netip.Addr) {
	h.mu.Lock()
	hc := h.hosts[hello.Code]
	why := ""
	switch {
	case hc == nil:
		why = "no host connected for this code"
	case len(hc.peers) >= h.maxPeers || hc.perIP[ip] >= h.maxPeersIP:
		why = "too many players joining"
	}
	if why != "" {
		h.mu.Unlock()
		fail(c, why)
		return
	}
	p := h.newPeer(c)
	defer p.stop()
	hc.next++
	id := strconv.Itoa(hc.next)
	hc.peers[id] = p
	hc.perIP[ip]++
	h.mu.Unlock()
	p.send(sigMsg{Type: "ready", Code: hello.Code})

	ctx, cancel := context.WithTimeout(context.Background(), h.joinTimeout)
	defer cancel()
	lim := rate.NewLimiter(h.msgRate, h.msgBurst)
	for {
		m, ok := h.read(ctx, c, lim)
		if !ok {
			break
		}
		if m.Type != "offer" && m.Type != "candidate" {
			p.send(sigMsg{Type: "error", Error: "expected offer or candidate"})
			continue
		}
		hc.p.send(sigMsg{Type: m.Type, Peer: id, Data: m.Data})
	}

	h.mu.Lock()
	_, stillThere := hc.peers[id]
	delete(hc.peers, id)
	if hc.perIP[ip]--; hc.perIP[ip] <= 0 {
		delete(hc.perIP, ip)
	}
	h.mu.Unlock()
	if stillThere {
		hc.p.send(sigMsg{Type: "leave", Peer: id})
	}
}

// closeCodes ends the host connections of listings that expired.
func (h *hub) closeCodes(codes []string) {
	for _, code := range codes {
		h.mu.Lock()
		hc := h.hosts[code]
		h.mu.Unlock()
		if hc != nil {
			hc.p.fail("listing expired")
		}
	}
}
