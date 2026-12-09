package main

import (
	"errors"
	"fmt"
	"math/rand/v2"
	"net"
	"sync"
	"sync/atomic"
	"time"
)

var (
	errTotalQuota = errors.New("total allocation quota reached")
	errNoPort     = errors.New("no free relay port")
	errNoTCPRelay = errors.New("TCP relaying is not offered")
)

// bucket is a token bucket of bytes; a rate of 0 lets everything through.
type bucket struct {
	mu     sync.Mutex
	rate   float64
	tokens float64
	last   time.Time
}

func newBucket(bytesPerSecond int64) *bucket {
	return &bucket{rate: float64(bytesPerSecond), tokens: float64(bytesPerSecond), last: time.Now()}
}

// take spends n bytes when they fit; one second of traffic is the most it saves up.
func (b *bucket) take(n int, now time.Time) bool {
	if b == nil || b.rate <= 0 {
		return true
	}
	b.mu.Lock()
	defer b.mu.Unlock()
	if dt := now.Sub(b.last).Seconds(); dt > 0 {
		b.tokens += dt * b.rate
		if b.tokens > b.rate {
			b.tokens = b.rate
		}
		b.last = now
	}
	if b.tokens < float64(n) {
		return false
	}
	b.tokens -= float64(n)
	return true
}

// Limits holds the relay's quotas and bandwidth limits and counts what is in use.
type Limits struct {
	UserQuota   int   // allocations of one user (the part of the user name after the colon)
	TotalQuota  int   // allocations in all
	MaxBPS      int64 // bytes per second of one allocation, each direction counted together
	TotalBPS    int64 // bytes per second of all allocations together
	Filter      *PeerFilter
	allocations atomic.Int64
	dropped     atomic.Int64
	total       *bucket
	mu          sync.Mutex
	users       map[string]int
}

// NewLimits prepares the counters.
func NewLimits(userQuota, totalQuota int, maxBPS, totalBPS int64, filter *PeerFilter) *Limits {
	return &Limits{UserQuota: userQuota, TotalQuota: totalQuota, MaxBPS: maxBPS, TotalBPS: totalBPS, Filter: filter,
		total: newBucket(totalBPS), users: map[string]int{}}
}

// Allocations is the number of relay sockets open now.
func (l *Limits) Allocations() int { return int(l.allocations.Load()) }

// Users is the number of distinct users with an allocation.
func (l *Limits) Users() int {
	l.mu.Lock()
	defer l.mu.Unlock()
	return len(l.users)
}

// Dropped is the number of packets dropped by the bandwidth limits or the peer filter.
func (l *Limits) Dropped() int64 { return l.dropped.Load() }

// QuotaOK is pion's QuotaHandler.
func (l *Limits) QuotaOK(username string) bool {
	if l.UserQuota <= 0 {
		return true
	}
	l.mu.Lock()
	defer l.mu.Unlock()
	return l.users[QuotaUser(username)] < l.UserQuota
}

// Created and Deleted follow pion's allocation events.
func (l *Limits) Created(username string) {
	l.mu.Lock()
	l.users[QuotaUser(username)]++
	l.mu.Unlock()
}

func (l *Limits) Deleted(username string) {
	u := QuotaUser(username)
	l.mu.Lock()
	if l.users[u] <= 1 {
		delete(l.users, u)
	} else {
		l.users[u]--
	}
	l.mu.Unlock()
}

// reserve takes one place of the total quota.
func (l *Limits) reserve() bool {
	for {
		n := l.allocations.Load()
		if l.TotalQuota > 0 && n >= int64(l.TotalQuota) {
			return false
		}
		if l.allocations.CompareAndSwap(n, n+1) {
			return true
		}
	}
}

// limitedConn is one allocation's relay socket: it drops what exceeds the bandwidth limits and what is addressed to a
// peer the filter refuses, and gives its quota place back when closed.
type limitedConn struct {
	net.PacketConn
	lim    *Limits
	own    *bucket
	closed atomic.Bool
}

func (c *limitedConn) allow(n int) bool {
	now := time.Now()
	if c.own.take(n, now) && c.lim.total.take(n, now) {
		return true
	}
	c.lim.dropped.Add(1)
	return false
}

func (c *limitedConn) ReadFrom(p []byte) (int, net.Addr, error) {
	for {
		n, addr, err := c.PacketConn.ReadFrom(p)
		if err != nil || c.allow(n) {
			return n, addr, err
		}
	}
}

func (c *limitedConn) WriteTo(p []byte, addr net.Addr) (int, error) {
	// pion asks the filter when a permission is made; this is the second line, for any path that skips it.
	if ua, ok := addr.(*net.UDPAddr); !ok || !c.lim.Filter.Allowed(ua.IP) {
		c.lim.dropped.Add(1)
		return len(p), nil
	}
	if !c.allow(len(p)) {
		return len(p), nil // UDP: a dropped packet is the sender's loss to handle, not an error
	}
	return c.PacketConn.WriteTo(p, addr)
}

func (c *limitedConn) Close() error {
	if c.closed.CompareAndSwap(false, true) {
		c.lim.allocations.Add(-1)
	}
	return c.PacketConn.Close()
}

// Generator is pion's RelayAddressGenerator: UDP relay sockets in a port range, counted against the total quota.
type Generator struct {
	RelayIP net.IP // announced to clients: the public address
	Bind    string // the address relay sockets listen on
	MinPort int
	MaxPort int
	Limits  *Limits
}

func (g *Generator) Validate() error {
	if g.RelayIP == nil || g.MinPort <= 0 || g.MaxPort < g.MinPort || g.MaxPort > 65535 || g.Limits == nil {
		return fmt.Errorf("relay ports %d-%d or relay address %v not valid", g.MinPort, g.MaxPort, g.RelayIP)
	}
	return nil
}

func (g *Generator) AllocatePacketConn(network string, requestedPort int) (net.PacketConn, net.Addr, error) {
	if !g.Limits.reserve() {
		return nil, nil, errTotalQuota
	}
	conn, port, err := g.listen(network, requestedPort)
	if err != nil {
		g.Limits.allocations.Add(-1)
		return nil, nil, err
	}
	wrapped := &limitedConn{PacketConn: conn, lim: g.Limits, own: newBucket(g.Limits.MaxBPS)}
	return wrapped, &net.UDPAddr{IP: g.RelayIP, Port: port}, nil
}

func (g *Generator) listen(network string, requested int) (net.PacketConn, int, error) {
	if requested != 0 {
		if requested < g.MinPort || requested > g.MaxPort {
			return nil, 0, errNoPort
		}
		conn, err := net.ListenPacket(network, net.JoinHostPort(g.Bind, fmt.Sprint(requested)))
		return conn, requested, err
	}
	count := g.MaxPort - g.MinPort + 1
	start := rand.IntN(count)
	for i := 0; i < count; i++ {
		port := g.MinPort + (start+i)%count
		conn, err := net.ListenPacket(network, net.JoinHostPort(g.Bind, fmt.Sprint(port)))
		if err == nil {
			return conn, port, nil
		}
	}
	return nil, 0, errNoPort
}

func (g *Generator) AllocateConn(string, int) (net.Conn, net.Addr, error) {
	return nil, nil, errNoTCPRelay
}
