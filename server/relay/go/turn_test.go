package main

import (
	"fmt"
	"net"
	"os"
	"path/filepath"
	"strconv"
	"testing"
	"time"

	"github.com/pion/turn/v4"
)

type testRelay struct {
	srv   *turn.Server
	addr  string
	creds *Credentials
	lim   *Limits
}

func freePort(t *testing.T) int {
	t.Helper()
	c, err := net.ListenPacket("udp4", "127.0.0.1:0")
	if err != nil {
		t.Fatal(err)
	}
	defer c.Close()
	return c.LocalAddr().(*net.UDPAddr).Port
}

func startTestRelay(t *testing.T, relayIP string, allow string, userQuota, totalQuota int, maxBPS int64) *testRelay {
	t.Helper()
	port := freePort(t)
	minPort := 20000 + port%20000
	cfg := Config{"turn-port": strconv.Itoa(port), "min-port": strconv.Itoa(minPort),
		"max-port": strconv.Itoa(minPort + 200), "realm": "shpc-relay", "tcp": "0", "listen-ip": ""}
	filter, err := NewPeerFilter(allow)
	if err != nil {
		t.Fatal(err)
	}
	lim := NewLimits(userQuota, totalQuota, maxBPS, 0, filter)
	creds := NewCredentials()
	creds.SetSecret("test-secret")
	srv, err := startTURN(cfg, net.ParseIP(relayIP).To4(), creds, lim)
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() { srv.Close() })
	return &testRelay{srv: srv, addr: fmt.Sprintf("127.0.0.1:%d", port), creds: creds, lim: lim}
}

func credsFor(secret, user string, valid time.Duration) (string, string) {
	name := fmt.Sprintf("%d:%s", time.Now().Add(valid).Unix(), user)
	return name, Password(secret, name)
}

func newClient(t *testing.T, server, user, pass string) *turn.Client {
	t.Helper()
	conn, err := net.ListenPacket("udp4", "127.0.0.1:0")
	if err != nil {
		t.Fatal(err)
	}
	c, err := turn.NewClient(&turn.ClientConfig{STUNServerAddr: server, TURNServerAddr: server, Username: user,
		Password: pass, Realm: "shpc-relay", Conn: conn, RTO: 200 * time.Millisecond})
	if err != nil {
		t.Fatal(err)
	}
	if err := c.Listen(); err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() { c.Close(); conn.Close() })
	return c
}

func waitFor(t *testing.T, what string, cond func() bool) {
	t.Helper()
	for deadline := time.Now().Add(5 * time.Second); time.Now().Before(deadline); time.Sleep(20 * time.Millisecond) {
		if cond() {
			return
		}
	}
	t.Fatalf("timed out waiting for %s", what)
}

func TestAllocationNeedsValidCredentials(t *testing.T) {
	r := startTestRelay(t, "127.0.0.1", "", 12, 100, 0)
	name, pass := credsFor("test-secret", "p-one", time.Hour)

	if _, err := newClient(t, r.addr, name, "wrong").Allocate(); err == nil {
		t.Error("wrong password allocated")
	}
	oldName, oldPass := credsFor("test-secret", "p-one", -time.Minute)
	if _, err := newClient(t, r.addr, oldName, oldPass).Allocate(); err == nil {
		t.Error("expired credentials allocated")
	}
	otherName, otherPass := credsFor("other-secret", "p-one", time.Hour)
	if _, err := newClient(t, r.addr, otherName, otherPass).Allocate(); err == nil {
		t.Error("another relay's credentials allocated")
	}

	c := newClient(t, r.addr, name, pass)
	// STUN binding (the game's ping) needs no credentials.
	if _, err := c.SendBindingRequest(); err != nil {
		t.Fatalf("binding: %v", err)
	}
	relayed, err := c.Allocate()
	if err != nil {
		t.Fatalf("valid credentials refused: %v", err)
	}
	if r.lim.Allocations() != 1 || r.lim.Users() != 1 {
		t.Fatalf("allocations %d users %d", r.lim.Allocations(), r.lim.Users())
	}

	relayed.Close()
	waitFor(t, "the allocation to be released", func() bool { return r.lim.Allocations() == 0 && r.lim.Users() == 0 })

	// Revoked: the master cleared the secret; new allocations are refused (and old ones cannot be refreshed).
	r.creds.SetSecret("")
	if _, err := newClient(t, r.addr, name, pass).Allocate(); err == nil {
		t.Error("allocated without a secret")
	}
}

func TestPermissionsToPrivatePeersRefused(t *testing.T) {
	r := startTestRelay(t, "127.0.0.1", "", 12, 100, 0)
	name, pass := credsFor("test-secret", "p-one", time.Hour)
	c := newClient(t, r.addr, name, pass)
	relayed, err := c.Allocate()
	if err != nil {
		t.Fatal(err)
	}
	defer relayed.Close()
	for _, peer := range []string{"127.0.0.1:9", "192.168.1.10:5000", "10.0.0.1:5000", "169.254.169.254:80",
		"172.16.5.5:5000", "100.64.0.1:5000", "0.0.0.0:9"} {
		addr, _ := net.ResolveUDPAddr("udp4", peer)
		if err := c.CreatePermission(addr); err == nil {
			t.Errorf("permission to %s granted", peer)
		}
	}
	public, _ := net.ResolveUDPAddr("udp4", "8.8.8.8:53")
	if err := c.CreatePermission(public); err != nil {
		t.Errorf("permission to a public address refused: %v", err)
	}
}

func TestQuotas(t *testing.T) {
	r := startTestRelay(t, "127.0.0.1", "", 2, 3, 0)
	var conns []net.PacketConn
	allocate := func(user string) error {
		name, pass := credsFor("test-secret", user, time.Hour)
		pc, err := newClient(t, r.addr, name, pass).Allocate()
		if err == nil {
			conns = append(conns, pc)
		}
		return err
	}
	for i := 0; i < 2; i++ {
		if err := allocate("p-one"); err != nil {
			t.Fatalf("allocation %d of p-one: %v", i, err)
		}
	}
	if allocate("p-one") == nil {
		t.Error("user quota not enforced")
	}
	if err := allocate("p-two"); err != nil {
		t.Fatalf("p-two: %v", err)
	}
	if allocate("p-three") == nil {
		t.Error("total quota not enforced")
	}
	for _, c := range conns {
		c.Close()
	}
	waitFor(t, "every allocation to be released", func() bool { return r.lim.Allocations() == 0 })
	if err := allocate("p-one"); err != nil {
		t.Errorf("quota not given back: %v", err)
	}
}

// lanIPv4 is an address of this host other than loopback, to stand for a peer.
func lanIPv4() string {
	addrs, _ := net.InterfaceAddrs()
	for _, a := range addrs {
		if n, ok := a.(*net.IPNet); ok && n.IP.To4() != nil && !n.IP.IsLoopback() && !n.IP.IsLinkLocalUnicast() {
			return n.IP.String()
		}
	}
	return ""
}

func TestRelaysDataWithinTheBandwidthLimit(t *testing.T) {
	lan := lanIPv4()
	if lan == "" {
		t.Skip("no non-loopback IPv4 address")
	}
	const maxBPS = 20000
	r := startTestRelay(t, lan, lan, 12, 100, maxBPS)
	peer, err := net.ListenPacket("udp4", lan+":0")
	if err != nil {
		t.Fatal(err)
	}
	defer peer.Close()
	name, pass := credsFor("test-secret", "p-one", time.Hour)
	c := newClient(t, r.addr, name, pass)
	relayed, err := c.Allocate()
	if err != nil {
		t.Fatal(err)
	}
	defer relayed.Close()

	// Both ways work.
	if _, err := relayed.WriteTo([]byte("hello"), peer.LocalAddr()); err != nil {
		t.Fatal(err)
	}
	buf := make([]byte, 1500)
	_ = peer.SetReadDeadline(time.Now().Add(3 * time.Second))
	n, from, err := peer.ReadFrom(buf)
	if err != nil || string(buf[:n]) != "hello" {
		t.Fatalf("peer got %q, %v", buf[:n], err)
	}
	if _, err := peer.WriteTo([]byte("back"), from); err != nil {
		t.Fatal(err)
	}
	_ = relayed.SetReadDeadline(time.Now().Add(3 * time.Second))
	n, _, err = relayed.ReadFrom(buf)
	if err != nil || string(buf[:n]) != "back" {
		t.Fatalf("client got %q, %v", buf[:n], err)
	}

	// 100 KB at once through a 20 KB/s allocation: about one second's worth gets through.
	payload := make([]byte, 1000)
	time.Sleep(time.Second) // let the bucket fill again
	for i := 0; i < 100; i++ {
		_, _ = relayed.WriteTo(payload, peer.LocalAddr())
	}
	got := 0
	_ = peer.SetReadDeadline(time.Now().Add(500 * time.Millisecond))
	for {
		if _, _, err := peer.ReadFrom(buf); err != nil {
			break
		}
		got++
	}
	if got < 10 || got > 30 {
		t.Errorf("%d of 100 packets passed a %d B/s limit", got, maxBPS)
	}
	if r.lim.Dropped() == 0 {
		t.Error("nothing counted as dropped")
	}
}

func TestTestDelayOnlyWhenAsked(t *testing.T) {
	conn, err := net.ListenPacket("udp4", "127.0.0.1:0")
	if err != nil {
		t.Fatal(err)
	}
	defer conn.Close()
	if got := testDelay(conn, func(string) string { return "" }); got != conn {
		t.Fatal("a relay without the test variable must keep its own conn")
	}
	file := filepath.Join(t.TempDir(), "delay")
	if err := os.WriteFile(file, []byte("120\n"), 0o600); err != nil {
		t.Fatal(err)
	}
	wrapped := testDelay(conn, func(k string) string {
		if k == "SH_RELAY_TEST_DELAY_FILE" {
			return file
		}
		return ""
	})
	d, ok := wrapped.(*delayedConn)
	if !ok || d.ms.Load() != 120 {
		t.Fatalf("the delay file was not read: %#v", wrapped)
	}
	peer, err := net.ListenPacket("udp4", "127.0.0.1:0")
	if err != nil {
		t.Fatal(err)
	}
	defer peer.Close()
	start := time.Now()
	if _, err := wrapped.WriteTo([]byte("x"), peer.LocalAddr()); err != nil {
		t.Fatal(err)
	}
	buf := make([]byte, 8)
	_ = peer.SetReadDeadline(time.Now().Add(2 * time.Second))
	if _, _, err := peer.ReadFrom(buf); err != nil {
		t.Fatal(err)
	}
	if time.Since(start) < 100*time.Millisecond {
		t.Fatalf("the packet came after %v, not held back", time.Since(start))
	}
}
