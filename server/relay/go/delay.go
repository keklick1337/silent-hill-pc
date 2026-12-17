package main

import (
	"net"
	"os"
	"strconv"
	"strings"
	"sync/atomic"
	"time"
)

// Tests of the game's relay switch on one machine (docs/coop/relay.md, "Testing"): SH_RELAY_TEST_DELAY_FILE names a
// file holding a number of milliseconds, read again every half second, by which everything the relay sends from its
// TURN port is held back (STUN answers and relayed data alike), so one relay can be made slow in the middle of a
// game. Unset (always on a real relay), nothing is wrapped.

// delayedConn holds every packet it writes for the current delay; reads and everything else are the conn's own.
type delayedConn struct {
	net.PacketConn
	ms *atomic.Int64
}

func (c *delayedConn) WriteTo(p []byte, addr net.Addr) (int, error) {
	d := c.ms.Load()
	if d <= 0 {
		return c.PacketConn.WriteTo(p, addr)
	}
	buf := append([]byte(nil), p...)
	time.AfterFunc(time.Duration(d)*time.Millisecond, func() { _, _ = c.PacketConn.WriteTo(buf, addr) })
	return len(p), nil
}

// testDelay wraps conn when the test variable is set, and keeps its delay in step with the file.
func testDelay(conn net.PacketConn, getenv func(string) string) net.PacketConn {
	path := getenv("SH_RELAY_TEST_DELAY_FILE")
	if path == "" {
		return conn
	}
	ms := &atomic.Int64{}
	read := func() {
		data, err := os.ReadFile(path)
		if err != nil {
			ms.Store(0)
			return
		}
		v, err := strconv.ParseInt(strings.TrimSpace(string(data)), 10, 64)
		if err != nil || v < 0 || v > 5000 {
			v = 0
		}
		if old := ms.Swap(v); old != v {
			logf("test delay %d ms", v)
		}
	}
	read()
	go func() {
		for range time.Tick(500 * time.Millisecond) {
			read()
		}
	}()
	return &delayedConn{PacketConn: conn, ms: ms}
}
