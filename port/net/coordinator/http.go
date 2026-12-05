package main

import (
	"encoding/json"
	"net/http"
	"net/netip"
	"strings"
	"time"

	"github.com/coder/websocket"
)

type httpAPI struct {
	reg          *registry
	hub          *hub
	lim          *ipLimiter
	realIPHeader string         // set behind a reverse proxy, e.g. X-Real-IP
	trusted      []netip.Prefix // the proxies whose realIPHeader is believed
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
	mux.Handle("GET /servers", http.TimeoutHandler(http.HandlerFunc(a.servers), 5*time.Second, ""))
	mux.Handle("GET /code/{code}", http.TimeoutHandler(http.HandlerFunc(a.code), 5*time.Second, ""))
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

func writeJSON(w http.ResponseWriter, v any) {
	w.Header().Set("Content-Type", "application/json")
	w.Header().Set("Access-Control-Allow-Origin", "*")
	json.NewEncoder(w).Encode(v)
}

func (a *httpAPI) servers(w http.ResponseWriter, r *http.Request) {
	writeJSON(w, a.reg.list(time.Now()))
}

func (a *httpAPI) code(w http.ResponseWriter, r *http.Request) {
	e, ok := a.reg.lookup(strings.ToUpper(r.PathValue("code")), time.Now())
	if !ok {
		w.Header().Set("Access-Control-Allow-Origin", "*")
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
