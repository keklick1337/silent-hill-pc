// shpc-relay is the relay of Silent Hill PC's multiplayer (docs/coop/relay.md): a TURN server (pion/turn) that
// registers with the master server, reports to it, and accepts the short-lived credentials the master hands out with
// the secret it gave the relay. One static program, for small servers.
package main

import (
	"errors"
	"flag"
	"fmt"
	"net"
	"net/netip"
	"os"
	"os/signal"
	"path/filepath"
	"regexp"
	"runtime/debug"
	"strconv"
	"strings"
	"syscall"
	"time"

	"github.com/pion/logging"
	"github.com/pion/turn/v4"
)

func logf(format string, args ...any) {
	fmt.Fprintf(os.Stderr, "shpc-relay: "+format+"\n", args...)
}

var turnHostRe = regexp.MustCompile(`^turns?:(?:\[([0-9A-Fa-f:.]+)\]|([0-9.]+)):\d+`)

// turnHostIP is the address in a TURN URL when it names one rather than a host name.
func turnHostIP(url string) string {
	m := turnHostRe.FindStringSubmatch(url)
	if m == nil {
		return ""
	}
	a, err := netip.ParseAddr(m[1] + m[2])
	if err != nil {
		return ""
	}
	return a.String()
}

// relayIPv4 is the address announced for relayed ports: the configured one, the TURN URL's, or the one the master saw.
func relayIPv4(cfg Config, publicIP string) (net.IP, error) {
	for _, c := range []string{cfg["external-ip"], turnHostIP(cfg["turn-url"]), publicIP} {
		if c == "" {
			continue
		}
		a, err := netip.ParseAddr(c)
		if err == nil && a.Unmap().Is4() {
			return net.IP(a.Unmap().AsSlice()), nil
		}
		return nil, fmt.Errorf("%q is not an IPv4 address: set --external-ip", c)
	}
	return nil, errors.New("the public address is unknown: set --external-ip")
}

func startTURN(cfg Config, relayIP net.IP, creds *Credentials, lim *Limits) (*turn.Server, error) {
	port, err := cfg.Int("turn-port")
	if err != nil {
		return nil, err
	}
	minPort, err := cfg.Int("min-port")
	if err != nil {
		return nil, err
	}
	maxPort, err := cfg.Int("max-port")
	if err != nil {
		return nil, err
	}
	listen := strings.FieldsFunc(cfg["listen-ip"], func(r rune) bool { return r == ',' || r == ' ' })
	bind := "0.0.0.0"
	if len(listen) == 1 {
		bind = listen[0]
	}
	if len(listen) == 0 {
		listen = []string{"0.0.0.0"}
	}
	gen := &Generator{RelayIP: relayIP, Bind: bind, MinPort: minPort, MaxPort: maxPort, Limits: lim}
	permit := func(_ net.Addr, peer net.IP) bool { return lim.Filter.Allowed(peer) }
	sc := turn.ServerConfig{
		Realm: cfg["realm"],
		AuthHandler: func(username, realm string, _ net.Addr) ([]byte, bool) {
			return creds.Key(username, realm)
		},
		QuotaHandler: func(username, _ string, _ net.Addr) bool { return lim.QuotaOK(username) },
		EventHandler: turn.EventHandler{
			OnAllocationCreated: func(_, _ net.Addr, _, username, _ string, _ net.Addr, _ int) { lim.Created(username) },
			OnAllocationDeleted: func(_, _ net.Addr, _, username, _ string) { lim.Deleted(username) },
		},
		LoggerFactory: quietLogger(),
	}
	closeAll := func() {
		for _, p := range sc.PacketConnConfigs {
			p.PacketConn.Close()
		}
		for _, l := range sc.ListenerConfigs {
			l.Listener.Close()
		}
	}
	for _, ip := range listen {
		addr := net.JoinHostPort(ip, strconv.Itoa(port))
		udp, err := net.ListenPacket("udp4", addr)
		if err != nil {
			closeAll()
			return nil, err
		}
		sc.PacketConnConfigs = append(sc.PacketConnConfigs,
			turn.PacketConnConfig{PacketConn: testDelay(udp, os.Getenv), RelayAddressGenerator: gen,
				PermissionHandler: permit})
		if cfg["tcp"] != "0" {
			tcp, err := net.Listen("tcp4", addr)
			if err != nil {
				closeAll()
				return nil, err
			}
			sc.ListenerConfigs = append(sc.ListenerConfigs,
				turn.ListenerConfig{Listener: tcp, RelayAddressGenerator: gen, PermissionHandler: permit})
		}
	}
	srv, err := turn.NewServer(sc)
	if err != nil {
		closeAll()
		return nil, err
	}
	logf("TURN on %s port %d (udp%s), relay ports %d-%d announced at %s", strings.Join(listen, ","), port,
		map[bool]string{true: "+tcp", false: ""}[cfg["tcp"] != "0"], minPort, maxPort, relayIP)
	return srv, nil
}

// quietLogger keeps pion to warnings and errors: a busy relay must not fill a small disk with its log.
func quietLogger() logging.LoggerFactory {
	f := logging.NewDefaultLoggerFactory()
	f.DefaultLogLevel = logging.LogLevelWarn
	return f
}

func run() int {
	cfg, err := loadConfig(os.Args[1:], os.Getenv, os.Stderr)
	if err != nil {
		if errors.Is(err, flag.ErrHelp) {
			return 0
		}
		logf("%v", err)
		return 2
	}
	if cfg["master"] == "" {
		logf("no master: give its URL as an argument, --master, SH_RELAY_MASTER or in relay.conf")
		return 2
	}
	if mb, err := cfg.Int("memory-mb"); err == nil && mb > 0 {
		debug.SetMemoryLimit(int64(mb) << 20)
	}
	ints := map[string]int{}
	for _, k := range []string{"turn-port", "user-quota", "total-quota", "max-bps", "total-bps"} {
		if ints[k], err = cfg.Int(k); err != nil {
			logf("%v", err)
			return 2
		}
	}
	filter, err := NewPeerFilter(cfg["allow-peers"])
	if err != nil {
		logf("%v", err)
		return 2
	}
	if cfg["allow-peers"] != "" {
		logf("peers allowed in private networks %s: for a LAN test only", cfg["allow-peers"])
	}
	lim := NewLimits(ints["user-quota"], ints["total-quota"], int64(ints["max-bps"]), int64(ints["total-bps"]), filter)
	creds := NewCredentials()
	agent := NewAgent(cfg["master"], cfg["state"], creds)
	agent.Load = func() (int, int) { return lim.Allocations(), lim.Users() }

	stop := make(chan os.Signal, 1)
	signal.Notify(stop, syscall.SIGINT, syscall.SIGTERM)
	wait := func(d time.Duration) bool {
		select {
		case <-stop:
			return false
		case <-time.After(d):
			return true
		}
	}

	cache := filepath.Join(filepath.Dir(cfg["state"]), "geoip.json")
	geoIP := func() string {
		ip := turnHostIP(cfg["turn-url"])
		if ip == "" {
			ip = cfg["external-ip"]
		}
		if ip == "" {
			ip = agent.State.PublicIP
		}
		// A private address has no place: the services then locate the address the relay's requests come from.
		if a, err := netip.ParseAddr(ip); err == nil && !defaultFilter.AllowedAddr(a) {
			ip = ""
		}
		return geoipName(cache, cfg["geoip-url"], ip, geoipFetch, time.Now())
	}
	name := cfg["name"]
	var geoRetry time.Time
	if name == "" {
		if name = geoIP(); name != "" {
			logf("name by GeoIP: %s", name)
		} else {
			logf("GeoIP lookup failed: the relay is named by its address for now")
			geoRetry = time.Now().Add(geoipRetry)
		}
	}
	reg := Registration{Key: cfg["key"], Name: name, Region: cfg["region"], TurnURL: cfg["turn-url"],
		TurnPort: ints["turn-port"], Stun: cfg["stun"]}

	var srv *turn.Server
	defer func() {
		if srv != nil {
			srv.Close()
		}
	}()
	for {
		for !agent.Register(reg) {
			if !wait(30 * time.Second) {
				return 0
			}
		}
		if srv == nil {
			ip, err := relayIPv4(cfg, agent.State.PublicIP)
			if err != nil {
				logf("%v", err)
				return 1
			}
			if srv, err = startTURN(cfg, ip, creds, lim); err != nil {
				logf("TURN: %v", err)
				return 1
			}
		}
		next := agent.Report()
		if !geoRetry.IsZero() && time.Now().After(geoRetry) {
			if found := geoIP(); found != "" {
				logf("name by GeoIP: %s", found)
				reg.Name, agent.Rename, geoRetry = found, found, time.Time{}
			} else {
				geoRetry = time.Now().Add(geoipRetry)
			}
		}
		if !wait(next) {
			logf("stopping")
			return 0
		}
	}
}

func main() {
	os.Exit(run())
}
