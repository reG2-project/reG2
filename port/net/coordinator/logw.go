package main

import (
	"fmt"
	"io"
	"sync/atomic"
)

// logWriter hands log lines to a goroutine that writes them, and drops them when it is behind: a stuck journald or a
// full disk must not stop the goroutines that log.
type logWriter struct {
	lines   chan []byte
	dropped atomic.Int64
}

func newLogWriter(w io.Writer, queue int) *logWriter {
	l := &logWriter{lines: make(chan []byte, queue)}
	go func() {
		for b := range l.lines {
			w.Write(b)
		}
	}()
	return l
}

func (l *logWriter) Write(b []byte) (int, error) {
	line := append([]byte(nil), b...)
	if n := l.dropped.Load(); n > 0 {
		line = append(fmt.Appendf(nil, "(%d log lines dropped)\n", n), line...)
	}
	select {
	case l.lines <- line:
		l.dropped.Store(0)
	default:
		l.dropped.Add(1)
	}
	return len(b), nil
}
