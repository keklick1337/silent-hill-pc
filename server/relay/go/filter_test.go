package main

import (
	"net"
	"testing"
)

func TestPeerFilterDefault(t *testing.T) {
	f, err := NewPeerFilter("")
	if err != nil {
		t.Fatal(err)
	}
	denied := []string{
		"127.0.0.1", "127.255.0.9", "0.0.0.0", "10.1.2.3", "172.16.0.1", "172.31.255.255", "192.168.8.178",
		"169.254.169.254", "169.254.1.1", "100.64.0.1", "224.0.0.1", "239.255.255.250", "255.255.255.255",
		"240.0.0.1", "198.18.0.1", "192.0.0.1", "192.0.2.1",
		"::1", "::", "fe80::1", "fc00::1", "fd00:ec2::254", "ff02::1", "::ffff:127.0.0.1", "::ffff:169.254.169.254",
		"::ffff:192.168.1.1", "64:ff9b::a00:1", "2002:c0a8:101::1", "2001:db8::1",
	}
	for _, s := range denied {
		if f.Allowed(net.ParseIP(s)) {
			t.Errorf("%s allowed", s)
		}
	}
	allowed := []string{"8.8.8.8", "1.1.1.1", "172.32.0.1", "100.128.0.1", "93.184.216.34", "2a00:1450:4001::1",
		"::ffff:8.8.8.8"}
	for _, s := range allowed {
		if !f.Allowed(net.ParseIP(s)) {
			t.Errorf("%s denied", s)
		}
	}
	if f.Allowed(nil) {
		t.Error("nil allowed")
	}
}

func TestPeerFilterAllowList(t *testing.T) {
	f, err := NewPeerFilter("192.168.8.0/24, 10.0.0.5")
	if err != nil {
		t.Fatal(err)
	}
	for _, s := range []string{"192.168.8.178", "10.0.0.5", "::ffff:192.168.8.1", "8.8.8.8"} {
		if !f.Allowed(net.ParseIP(s)) {
			t.Errorf("%s denied", s)
		}
	}
	for _, s := range []string{"192.168.9.1", "10.0.0.6", "172.16.0.1"} {
		if f.Allowed(net.ParseIP(s)) {
			t.Errorf("%s allowed", s)
		}
	}
	// The allow list never opens the relay's own host, link-local (metadata) or multicast.
	f, _ = NewPeerFilter("0.0.0.0/0, ::/0")
	for _, s := range []string{"127.0.0.1", "169.254.169.254", "224.0.0.1", "::1", "fe80::1", "0.0.0.0"} {
		if f.Allowed(net.ParseIP(s)) {
			t.Errorf("%s allowed by 0.0.0.0/0", s)
		}
	}
	if !f.Allowed(net.ParseIP("192.168.1.1")) {
		t.Error("192.168.1.1 denied by 0.0.0.0/0")
	}
	if _, err := NewPeerFilter("192.168.1.0/33"); err == nil {
		t.Error("bad network accepted")
	}
	if _, err := NewPeerFilter("not-an-ip"); err == nil {
		t.Error("bad address accepted")
	}
}
