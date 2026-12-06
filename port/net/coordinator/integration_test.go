package main

import (
	"context"
	"encoding/json"
	"fmt"
	"net"
	"net/http"
	"net/netip"
	"testing"
	"time"

	"github.com/pion/stun/v3"
)

// A fake game server heartbeats over UDP, answers the probe from the same socket and shows up as
// reachable in the list; once it stops, its listing and code go.
func TestIntegration(t *testing.T) {
	c, err := start(testConfig())
	if err != nil {
		t.Fatal(err)
	}
	ctx, cancel := context.WithCancel(context.Background())
	defer cancel()
	go c.run(ctx)
	coord := c.udp.conn.LocalAddr().(*net.UDPAddr)
	base := "http://" + c.ln.Addr().String()

	game, err := net.ListenUDP("udp", &net.UDPAddr{IP: net.IPv4(127, 0, 0, 1)})
	if err != nil {
		t.Fatal(err)
	}
	defer game.Close()
	acks := make(chan ack, 4)
	probeFrom := make(chan int, 4)
	hb := heartbeat{Nonce: 42, Players: 1, Max: 6, Name: "Test game", Map: "downtown-6p", Build: "v0.9.0-abc1234"}
	first := hb.encode()
	go func() {
		buf := make([]byte, 1500)
		for {
			n, from, err := game.ReadFromUDP(buf)
			if err != nil {
				return
			}
			switch packetType(buf[:n]) {
			case msgProbe:
				probeFrom <- from.Port
				buf[4] = msgProbeReply
				game.WriteToUDP(buf[:probeSize], from)
			case msgAck:
				a, _ := parseAck(buf[:n])
				acks <- a
			case msgCookie:
				_, hb.Cookie, _ = parseCookie(buf[:n])
				game.WriteToUDP(hb.encode(), coord)
			}
		}
	}()
	game.WriteToUDP(first, coord)
	var a ack
	select {
	case a = <-acks:
	case <-time.After(2 * time.Second):
		t.Fatal("no ack")
	}
	if a.Nonce != 42 || !validCode(a.Code) || a.Interval != 1 {
		t.Fatalf("ack %+v", a)
	}
	if p := <-probeFrom; p == coord.Port {
		t.Fatal("probe sent from the heartbeat port")
	}

	var e Entry
	for i := 0; i < 20 && !e.Reachable; i++ {
		time.Sleep(100 * time.Millisecond)
		var list []Entry
		getJSON(t, base+"/servers", &list)
		if len(list) == 1 {
			e = list[0]
		}
	}
	if !e.Reachable || e.Address != game.LocalAddr().String() || e.Code != a.Code || e.Name != "Test game" {
		t.Fatalf("listing %+v", e)
	}
	if getJSON(t, base+"/code/"+a.Code, &e); e.Map != "downtown-6p" {
		t.Fatalf("lookup %+v", e)
	}

	stunRequest := func(setters ...stun.Setter) []byte {
		m := stun.MustBuild(append([]stun.Setter{stun.TransactionID, stun.BindingRequest}, setters...)...)
		stunConn, _ := net.DialUDP("udp", nil, coord)
		defer stunConn.Close()
		stunConn.Write(m.Raw)
		stunConn.SetReadDeadline(time.Now().Add(500 * time.Millisecond))
		buf := make([]byte, 1500)
		n, err := stunConn.Read(buf)
		if err != nil {
			return nil
		}
		var xor stun.XORMappedAddress
		resp := &stun.Message{Raw: buf[:n]}
		if resp.Decode() != nil || xor.GetFrom(resp) != nil || xor.Port != stunConn.LocalAddr().(*net.UDPAddr).Port {
			t.Fatalf("bad STUN answer")
		}
		return buf[:n]
	}
	if stunRequest() == nil {
		t.Fatal("bare 20 byte STUN request not answered")
	}
	if stunRequest(stun.NewSoftware("reG2 v0.9.0")) == nil {
		t.Fatal("STUN request with an attribute not answered")
	}

	gone := false
	for i := 0; i < 50 && !gone; i++ {
		time.Sleep(100 * time.Millisecond)
		resp, err := http.Get(base + "/code/" + a.Code)
		if err != nil {
			t.Fatal(err)
		}
		resp.Body.Close()
		gone = resp.StatusCode == http.StatusNotFound
	}
	if !gone {
		t.Fatal("listing kept after the heartbeats stopped")
	}
}

// A heartbeat naming a public port (a router's UPnP mapping) gets the probe there, and the list shows that port.
func TestIntegrationPublicPort(t *testing.T) {
	c, err := start(testConfig())
	if err != nil {
		t.Fatal(err)
	}
	ctx, cancel := context.WithCancel(context.Background())
	defer cancel()
	go c.run(ctx)
	heartbeats, err := net.ListenUDP("udp", &net.UDPAddr{IP: net.IPv4(127, 0, 0, 1)})
	if err != nil {
		t.Fatal(err)
	}
	defer heartbeats.Close()
	mapped, err := net.ListenUDP("udp", &net.UDPAddr{IP: net.IPv4(127, 0, 0, 1)})
	if err != nil {
		t.Fatal(err)
	}
	defer mapped.Close()
	port := mapped.LocalAddr().(*net.UDPAddr).Port
	hb := heartbeat{Nonce: 1, PublicPort: uint16(port), Max: 6, Name: "Mapped", Map: "downtown-6p", Build: "v0.9.0"}
	coord := c.udp.conn.LocalAddr().(*net.UDPAddr)
	first := hb.encode()
	go func() {
		buf := make([]byte, 1500)
		for {
			n, _, err := heartbeats.ReadFromUDP(buf)
			if err != nil {
				return
			}
			if packetType(buf[:n]) == msgCookie {
				_, hb.Cookie, _ = parseCookie(buf[:n])
				heartbeats.WriteToUDP(hb.encode(), coord)
			}
		}
	}()
	go func() {
		buf := make([]byte, 1500)
		for {
			n, from, err := mapped.ReadFromUDP(buf)
			if err != nil {
				return
			}
			if packetType(buf[:n]) == msgProbe {
				buf[4] = msgProbeReply
				mapped.WriteToUDP(buf[:probeSize], from)
			}
		}
	}()
	heartbeats.WriteToUDP(first, coord)
	var e Entry
	for i := 0; i < 20 && !e.Reachable; i++ {
		time.Sleep(100 * time.Millisecond)
		var list []Entry
		getJSON(t, "http://"+c.ln.Addr().String()+"/servers", &list)
		if len(list) == 1 {
			e = list[0]
		}
	}
	if !e.Reachable || e.Address != mapped.LocalAddr().String() {
		t.Fatalf("listing %+v, want reachable at %v", e, mapped.LocalAddr())
	}
}

// STUN answers are larger than a bare request, so the per-IP rate limit is what bounds them.
func TestStunRateLimit(t *testing.T) {
	c, err := start(testConfig())
	if err != nil {
		t.Fatal(err)
	}
	ctx, cancel := context.WithCancel(context.Background())
	defer cancel()
	go c.run(ctx)
	conn, err := net.DialUDP("udp", nil, c.udp.conn.LocalAddr().(*net.UDPAddr))
	if err != nil {
		t.Fatal(err)
	}
	defer conn.Close()
	for i := 0; i < 60; i++ {
		conn.Write(stun.MustBuild(stun.TransactionID, stun.BindingRequest).Raw)
	}
	answers := 0
	buf := make([]byte, 1500)
	for {
		conn.SetReadDeadline(time.Now().Add(300 * time.Millisecond))
		if _, err := conn.Read(buf); err != nil {
			break
		}
		answers++
	}
	if answers == 0 || answers > 25 {
		t.Fatalf("%d answers to 60 STUN requests at once", answers)
	}
}

func testConfig() config {
	return config{UDP: "127.0.0.1:0", Probe: "127.0.0.1:0", HTTP: "127.0.0.1:0", Heartbeat: time.Second, MaxConns: 100,
		MaxConnsIP: 100, WriteTimeout: 2 * time.Second, Registry: registryConfig{TTL: 2 * time.Second, ProbeInterval: time.Second, MaxPerIP: 4, MaxListings: 10}}
}

func getJSON(t *testing.T, url string, v any) {
	t.Helper()
	resp, err := http.Get(url)
	if err != nil {
		t.Fatal(err)
	}
	defer resp.Body.Close()
	if resp.StatusCode != http.StatusOK {
		t.Fatal(fmt.Sprint(url, ": ", resp.Status))
	}
	if err := json.NewDecoder(resp.Body).Decode(v); err != nil {
		t.Fatal(err)
	}
}

func TestHeartbeatFlag(t *testing.T) {
	for _, d := range []time.Duration{0, 500 * time.Millisecond, 1500 * time.Millisecond, 121 * time.Second, 300 * time.Second} {
		if _, err := start(config{Heartbeat: d, Registry: registryConfig{TTL: time.Hour}}); err == nil {
			t.Errorf("heartbeat %v accepted", d)
		}
	}
	if _, err := start(config{Heartbeat: 10 * time.Second, Registry: registryConfig{TTL: 5 * time.Second}}); err == nil {
		t.Error("ttl shorter than the heartbeat accepted")
	}
}

// A joiner's punch request: the server of the code is told the joiner's address, the joiner the server's; an unknown
// code gets a refusal, and no answer is larger than the request.
func TestPunch(t *testing.T) {
	c, err := start(config{UDP: "127.0.0.1:0", Probe: "127.0.0.1:0", HTTP: "127.0.0.1:0", Heartbeat: time.Second,
		Registry: registryConfig{TTL: 5 * time.Second, ProbeInterval: time.Minute, MaxPerIP: 4, MaxListings: 10}})
	if err != nil {
		t.Fatal(err)
	}
	ctx, cancel := context.WithCancel(context.Background())
	defer cancel()
	go c.run(ctx)
	coord := c.udp.conn.LocalAddr().(*net.UDPAddr)

	read := func(conn *net.UDPConn, typ int) []byte {
		buf := make([]byte, 1500)
		conn.SetReadDeadline(time.Now().Add(2 * time.Second))
		for {
			n, _, err := conn.ReadFromUDP(buf)
			if err != nil {
				t.Fatalf("no message %d: %v", typ, err)
			}
			if packetType(buf[:n]) == typ {
				return append([]byte(nil), buf[:n]...)
			}
		}
	}
	game, _ := net.ListenUDP("udp", &net.UDPAddr{IP: net.IPv4(127, 0, 0, 1)})
	defer game.Close()
	lan := netip.MustParseAddrPort("192.168.1.20:27920")
	hb := heartbeat{Nonce: 1, Max: 6, Name: "Punch test", Map: "m", Build: "b", LAN: []netip.AddrPort{lan}}
	game.WriteToUDP(hb.encode(), coord)
	_, hb.Cookie, _ = parseCookie(read(game, msgCookie))
	game.WriteToUDP(hb.encode(), coord)
	a, _ := parseAck(read(game, msgAck))

	joiner, _ := net.ListenUDP("udp", &net.UDPAddr{IP: net.IPv4(127, 0, 0, 1)})
	defer joiner.Close()
	// Without its address's cookie, a request gets the cookie only, and the server isn't told
	joiner.WriteToUDP(punchAsk{Nonce: 7, Code: a.Code}.encode(), coord)
	nonce, cookie, err := parseCookie(read(joiner, msgCookie))
	if err != nil || nonce != 7 {
		t.Fatalf("cookie %v, nonce %d", err, nonce)
	}
	joiner.WriteToUDP(punchAsk{Nonce: 7, Code: a.Code, Cookie: cookie}.encode(), coord)
	to := read(game, msgPunchTo)
	if want := encodePunchTo(joiner.LocalAddr().(*net.UDPAddr).AddrPort(), nil); string(to) != string(want) {
		t.Fatalf("punch-to %x, want %x", to, want)
	}
	reply := read(joiner, msgPunchReply)
	// The joiner shares the server's IP (127.0.0.1): it gets the LAN address too
	want := encodePunchReply(7, punchOK, game.LocalAddr().(*net.UDPAddr).AddrPort(), []netip.AddrPort{lan})
	if len(reply) > punchAskSize || string(reply) != string(want) {
		t.Fatalf("reply %x", reply)
	}
	joiner.WriteToUDP(punchAsk{Nonce: 8, Code: "ZZZZZZ", Cookie: cookie}.encode(), coord)
	if r := read(joiner, msgPunchReply); r[9] != punchNoCode {
		t.Fatalf("unknown code answered %x", r)
	}
	// The joiner's LAN address goes to the server when both have the same public IP (here 127.0.0.1), not to another
	joinerLAN := []netip.AddrPort{netip.MustParseAddrPort("192.168.1.30:40000")}
	joiner.WriteToUDP(punchAsk{Nonce: 10, Code: a.Code, Cookie: cookie, LAN: joinerLAN}.encode(), coord)
	if to, want := read(game, msgPunchTo), encodePunchTo(joiner.LocalAddr().(*net.UDPAddr).AddrPort(), joinerLAN); string(to) != string(want) {
		t.Fatalf("punch-to with the LAN %x, want %x", to, want)
	}
	read(joiner, msgPunchReply)
	other, _ := net.ListenUDP("udp", &net.UDPAddr{IP: net.IPv4(127, 0, 0, 2)})
	if other != nil {
		defer other.Close()
		other.WriteToUDP(punchAsk{Nonce: 11, Code: a.Code, LAN: joinerLAN}.encode(), coord)
		_, otherCookie, _ := parseCookie(read(other, msgCookie))
		other.WriteToUDP(punchAsk{Nonce: 11, Code: a.Code, Cookie: otherCookie, LAN: joinerLAN}.encode(), coord)
		if to, want := read(game, msgPunchTo), encodePunchTo(other.LocalAddr().(*net.UDPAddr).AddrPort(), nil); string(to) != string(want) {
			t.Fatalf("another IP's LAN passed on: %x", to)
		}
	}
	// Unknown codes spend the HTTP lookups' budget: past it, a known code gets no answer either
	for c.udp.ipMisses.tokens(netip.MustParseAddr("127.0.0.1"), time.Now()) >= 1 {
		c.udp.ipMisses.allow(netip.MustParseAddr("127.0.0.1"), time.Now())
	}
	joiner.WriteToUDP(punchAsk{Nonce: 9, Code: a.Code, Cookie: cookie}.encode(), coord)
	joiner.SetReadDeadline(time.Now().Add(300 * time.Millisecond))
	if n, _, err := joiner.ReadFromUDP(make([]byte, 64)); err == nil {
		t.Fatalf("answered past the budget (%d bytes)", n)
	}
}
