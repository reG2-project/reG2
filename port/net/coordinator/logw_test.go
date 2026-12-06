package main

import (
	"bytes"
	"strings"
	"sync"
	"testing"
	"time"
)

type gateWriter struct {
	open chan struct{}
	mu   sync.Mutex
	buf  bytes.Buffer
}

func (g *gateWriter) Write(b []byte) (int, error) {
	<-g.open
	g.mu.Lock()
	defer g.mu.Unlock()
	return g.buf.Write(b)
}

// A stuck output blocks no writer: lines past the queue are dropped and counted in the next one.
func TestLogWriterNeverBlocks(t *testing.T) {
	g := &gateWriter{open: make(chan struct{})}
	l := newLogWriter(g, 4)
	done := make(chan struct{})
	go func() {
		for i := 0; i < 100; i++ {
			l.Write([]byte("line\n"))
		}
		close(done)
	}()
	select {
	case <-done:
	case <-time.After(2 * time.Second):
		t.Fatal("Write blocked on a stuck output")
	}
	close(g.open)
	written := func() string {
		g.mu.Lock()
		defer g.mu.Unlock()
		return g.buf.String()
	}
	for start := time.Now(); strings.Count(written(), "\n") < 5 && time.Since(start) < 2*time.Second; {
		time.Sleep(10 * time.Millisecond)
	}
	l.Write([]byte("after\n"))
	for start := time.Now(); !strings.Contains(written(), "after") && time.Since(start) < 2*time.Second; {
		time.Sleep(10 * time.Millisecond)
	}
	out := written()
	if !strings.Contains(out, "log lines dropped)\nafter\n") {
		t.Fatalf("no drop count before the next line: %q", out)
	}
}
