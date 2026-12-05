package main

import (
	"encoding/json"
	"net/http"
	"net/netip"
	"strconv"
	"strings"
	"sync"
	"time"

	"github.com/coder/websocket"
	"golang.org/x/time/rate"
)

type httpAPI struct {
	reg          *registry
	hub          *hub
	lim          *ipLimiter
	realIPHeader string         // set behind a reverse proxy, e.g. X-Real-IP
	trusted      []netip.Prefix // the proxies whose realIPHeader is believed
	writeTimeout time.Duration
	ipMisses     *ipLimiter    // unknown codes asked per IP, so codes can't be guessed
	misses       *rate.Limiter // unknown codes answered from all IPs, a ceiling far above real use

	listMu   sync.Mutex
	listAt   time.Time
	listBody []byte
}

func (a *httpAPI) isTrusted(ip netip.Addr) bool {
	for _, p := range a.trusted {
		if p.Contains(ip) {
			return true
		}
	}
	return false
}

func (a *httpAPI) handler() http.Handler {
	mux := http.NewServeMux()
	mux.HandleFunc("GET /servers", a.deadline(a.servers))
	mux.HandleFunc("GET /code/{code}", a.deadline(a.code))
	mux.HandleFunc("GET /signal", a.signal)
	return http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		if !a.lim.allow(a.clientIP(r), time.Now()) {
			http.Error(w, "too many requests", http.StatusTooManyRequests)
			return
		}
		mux.ServeHTTP(w, r)
	})
}

func remoteIP(r *http.Request) netip.Addr {
	ap, _ := netip.ParseAddrPort(r.RemoteAddr)
	return ap.Addr().Unmap()
}

func (a *httpAPI) clientIP(r *http.Request) netip.Addr {
	remote := remoteIP(r)
	if a.realIPHeader != "" && a.isTrusted(remote) {
		if ip, err := netip.ParseAddr(strings.TrimSpace(r.Header.Get(a.realIPHeader))); err == nil {
			return ip.Unmap()
		}
	}
	return remote
}

// deadline bounds the time to read and answer a plain request, so a client that doesn't read can't hold its answer.
// Not for /signal: the deadlines would outlive the request on the WebSocket's connection.
func (a *httpAPI) deadline(h http.HandlerFunc) http.HandlerFunc {
	return func(w http.ResponseWriter, r *http.Request) {
		rc := http.NewResponseController(w)
		t := time.Now().Add(a.writeTimeout)
		rc.SetReadDeadline(t)
		rc.SetWriteDeadline(t)
		h(w, r)
	}
}

func writeJSON(w http.ResponseWriter, v any) {
	w.Header().Set("Content-Type", "application/json")
	w.Header().Set("Access-Control-Allow-Origin", "*")
	json.NewEncoder(w).Encode(v)
}

// listJSON is the encoded list, made again once a second at most however many ask for it.
func (a *httpAPI) listJSON(now time.Time) []byte {
	a.listMu.Lock()
	defer a.listMu.Unlock()
	if a.listBody == nil || now.Sub(a.listAt) >= time.Second || now.Before(a.listAt) {
		b, _ := json.Marshal(a.reg.list(now))
		a.listBody, a.listAt = append(b, '\n'), now
	}
	return a.listBody
}

func (a *httpAPI) servers(w http.ResponseWriter, r *http.Request) {
	b := a.listJSON(time.Now())
	w.Header().Set("Content-Type", "application/json")
	w.Header().Set("Access-Control-Allow-Origin", "*")
	w.Header().Set("Content-Length", strconv.Itoa(len(b)))
	w.Write(b)
}

func (a *httpAPI) code(w http.ResponseWriter, r *http.Request) {
	w.Header().Set("Access-Control-Allow-Origin", "*")
	code := strings.ToUpper(r.PathValue("code"))
	if !validCode(code) {
		http.Error(w, "unknown code", http.StatusNotFound)
		return
	}
	// An IP past its budget waits for known codes too, or the answers would still tell them apart.
	ip, now := a.clientIP(r), time.Now()
	if a.ipMisses.tokens(ip, now) < 1 {
		http.Error(w, "too many unknown codes, try again later", http.StatusTooManyRequests)
		return
	}
	e, ok := a.reg.lookup(code, now)
	if !ok {
		a.ipMisses.allow(ip, now)
		if !a.misses.Allow() {
			http.Error(w, "too many unknown codes, try again later", http.StatusTooManyRequests)
			return
		}
		http.Error(w, "unknown code", http.StatusNotFound)
		return
	}
	writeJSON(w, e)
}

func (a *httpAPI) signal(w http.ResponseWriter, r *http.Request) {
	// Any origin: the signalling carries no cookie or credential a foreign page could abuse.
	c, err := websocket.Accept(w, r, &websocket.AcceptOptions{InsecureSkipVerify: true})
	if err != nil {
		return
	}
	a.hub.serve(c, a.clientIP(r))
}
