package main

import (
	"net"
	"testing"
	"time"
)

// heartbeater sends a heartbeat each period (with the cookie round trip) and reports its acks.
func heartbeater(t *testing.T, coord *net.UDPAddr, hb heartbeat, period time.Duration, stop <-chan struct{}) <-chan ack {
	conn, err := net.ListenUDP("udp", &net.UDPAddr{IP: net.IPv4(127, 0, 0, 1)})
	if err != nil {
		t.Fatal(err)
	}
	acks := make(chan ack, 100)
	go func() {
		<-stop
		conn.Close()
	}()
	go func() {
		buf := make([]byte, 1500)
		for {
			n, _, err := conn.ReadFromUDP(buf)
			if err != nil {
				return
			}
			switch packetType(buf[:n]) {
			case msgAck:
				a, _ := parseAck(buf[:n])
				select {
				case acks <- a:
				default:
				}
			case msgCookie:
				_, hb.Cookie, _ = parseCookie(buf[:n])
				conn.WriteToUDP(hb.encode(), coord)
			}
		}
	}()
	go func() {
		for {
			conn.WriteToUDP(hb.encode(), coord)
			select {
			case <-stop:
				return
			case <-time.After(period):
			}
		}
	}()
	return acks
}

// listings is how many games the registry holds.
func (r *registry) listings() int {
	r.mu.Lock()
	defer r.mu.Unlock()
	return len(r.byAddr)
}

// Junk at 1000 a second "from" a server's IP doesn't starve its heartbeats.
func TestSpoofStarve(t *testing.T) {
	cfg := testConfig()
	c := startTest(t, cfg)
	coord := c.udp.conn.LocalAddr().(*net.UDPAddr)
	stopVictim := make(chan struct{})
	defer close(stopVictim)
	victim := heartbeater(t, coord, heartbeat{Nonce: 1, Max: 6, Name: "Alice's game"}, cfg.Heartbeat, stopVictim)
	<-victim

	junk, _ := net.ListenUDP("udp", &net.UDPAddr{IP: net.IPv4(127, 0, 0, 1)})
	defer junk.Close()
	floodStop := make(chan struct{})
	go func() {
		for {
			select {
			case <-floodStop:
				return
			case <-time.After(time.Millisecond):
				junk.WriteToUDP([]byte{0}, coord)
			}
		}
	}()
	time.Sleep(500 * time.Millisecond)
	for len(victim) > 0 {
		<-victim
	}
	time.Sleep(cfg.Registry.TTL + time.Second)
	close(floodStop)
	if c.udp.reg.listings() != 1 || len(victim) == 0 {
		t.Fatalf("the flood starved the server: %d listings, %d acks", c.udp.reg.listings(), len(victim))
	}
}
