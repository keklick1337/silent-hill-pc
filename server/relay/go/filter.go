package main

import (
	"fmt"
	"net"
	"net/netip"
	"strings"
)

// Never relayed to, whatever the configuration: the relay's own host, multicast, and link-local, which holds the
// cloud metadata services (169.254.169.254, fd00:ec2::254 is caught by fc00::/7 below).
var alwaysDenied = mustPrefixes(
	"0.0.0.0/8", "127.0.0.0/8", "169.254.0.0/16", "224.0.0.0/4", "240.0.0.0/4",
	"::/128", "::1/128", "fe80::/10", "ff00::/8",
)

// Private, shared and reserved networks: denied unless the operator allows a part of them (a LAN test).
// fd00:ec2::254 (a metadata address) is in fc00::/7. NAT64 and 6to4 prefixes are denied because they can embed any
// IPv4 address, private ones included.
var deniedByDefault = mustPrefixes(
	"10.0.0.0/8", "100.64.0.0/10", "172.16.0.0/12", "192.0.0.0/24", "192.0.2.0/24", "192.88.99.0/24",
	"192.168.0.0/16", "198.18.0.0/15", "198.51.100.0/24", "203.0.113.0/24",
	"64:ff9b::/96", "64:ff9b:1::/48", "100::/64", "2001::/23", "2001:db8::/32", "2002::/16", "fc00::/7",
)

func mustPrefixes(list ...string) []netip.Prefix {
	out := make([]netip.Prefix, 0, len(list))
	for _, s := range list {
		out = append(out, netip.MustParsePrefix(s))
	}
	return out
}

// PeerFilter decides which peer addresses allocations may send to and receive from.
type PeerFilter struct {
	allowed []netip.Prefix
}

// NewPeerFilter takes the operator's allowed networks (comma or space separated CIDRs or addresses). They lift only
// the default denials: loopback, link-local, multicast and unspecified addresses stay denied.
func NewPeerFilter(allow string) (*PeerFilter, error) {
	f := &PeerFilter{}
	for _, item := range strings.FieldsFunc(allow, func(r rune) bool { return r == ',' || r == ' ' }) {
		var p netip.Prefix
		var err error
		if strings.Contains(item, "/") {
			p, err = netip.ParsePrefix(item)
		} else {
			var a netip.Addr
			a, err = netip.ParseAddr(item)
			if err == nil {
				p = netip.PrefixFrom(a, a.BitLen())
			}
		}
		if err != nil {
			return nil, fmt.Errorf("allowed peers: %q is not an address or a network", item)
		}
		f.allowed = append(f.allowed, p.Masked())
	}
	return f, nil
}

// Allowed reports whether ip may be a peer.
func (f *PeerFilter) Allowed(ip net.IP) bool {
	a, ok := netip.AddrFromSlice(ip)
	if !ok {
		return false
	}
	return f.AllowedAddr(a)
}

// AllowedAddr is Allowed for a netip.Addr.
func (f *PeerFilter) AllowedAddr(a netip.Addr) bool {
	// An IPv4-mapped IPv6 address is the IPv4 address it carries.
	a = a.Unmap().WithZone("")
	if !a.IsValid() {
		return false
	}
	for _, p := range alwaysDenied {
		if p.Contains(a) {
			return false
		}
	}
	if a == netip.AddrFrom4([4]byte{255, 255, 255, 255}) {
		return false
	}
	for _, p := range f.allowed {
		if p.Contains(a) {
			return true
		}
	}
	for _, p := range deniedByDefault {
		if p.Contains(a) {
			return false
		}
	}
	return true
}

// defaultFilter tells public addresses from the others, whatever the operator allowed.
var defaultFilter = &PeerFilter{}
