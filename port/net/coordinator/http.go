package main

import (
	"encoding/json"
	"net/http"
	"net/netip"
	"strconv"
	"strings"
	"sync"
	"time"
)

type httpAPI struct {
	reg          *registry
	lim          *ipLimiter
	realIPHeader string         // set behind a reverse proxy, e.g. X-Real-IP
	trusted      []netip.Prefix // the proxies whose realIPHeader is believed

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
	mux.HandleFunc("GET /servers", a.servers)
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
