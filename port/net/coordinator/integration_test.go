package main

import (
	"context"
	"encoding/json"
	"fmt"
	"net"
	"net/http"
	"testing"
	"time"
)

// A fake game server heartbeats over UDP, answers the probe from the same socket and shows up in the list; its acks
// tell its public address and that it is listed; once it stops, its listing goes.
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
	if a.Nonce != 42 || a.Public != game.LocalAddr().(*net.UDPAddr).AddrPort() || a.Interval != 1 {
		t.Fatalf("ack %+v", a)
	}
	if p := <-probeFrom; p == coord.Port {
		t.Fatal("probe sent from the heartbeat port")
	}

	var e Entry
	for i := 0; i < 20 && e.Address == ""; i++ {
		time.Sleep(100 * time.Millisecond)
		var list []Entry
		getJSON(t, base+"/servers", &list)
		if len(list) == 1 {
			e = list[0]
		}
	}
	if e.Address != game.LocalAddr().String() || e.Name != "Test game" || e.Map != "downtown-6p" || e.Password {
		t.Fatalf("listing %+v", e)
	}
	// An ack from before the probe's reply may still be queued (a cookie at a minute's turn has another heartbeat sent)
	game.WriteToUDP(hb.encode(), coord)
	for deadline := time.After(2 * time.Second); !a.Listed; {
		select {
		case a = <-acks:
		case <-deadline:
			t.Fatalf("no ack telling it is listed, last %+v", a)
		}
	}
	if !a.Reachable {
		t.Fatalf("listed, not reachable: %+v", a)
	}

	gone := false
	for i := 0; i < 50 && !gone; i++ {
		time.Sleep(100 * time.Millisecond)
		var list []Entry
		getJSON(t, base+"/servers", &list)
		gone = len(list) == 0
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
	for i := 0; i < 20 && e.Address == ""; i++ {
		time.Sleep(100 * time.Millisecond)
		var list []Entry
		getJSON(t, "http://"+c.ln.Addr().String()+"/servers", &list)
		if len(list) == 1 {
			e = list[0]
		}
	}
	if e.Address != mapped.LocalAddr().String() {
		t.Fatalf("listing %+v, want reachable at %v", e, mapped.LocalAddr())
	}
}

func testConfig() config {
	return config{UDP: "127.0.0.1:0", Probe: "127.0.0.1:0", HTTP: "127.0.0.1:0", Heartbeat: time.Second, MaxConns: 100,
		MaxConnsIP: 100, Timeout: 2 * time.Second, Registry: registryConfig{TTL: 2 * time.Second, ProbeInterval: time.Second, MaxPerIP: 4, MaxListings: 10}}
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
