package main

import (
	"bufio"
	"flag"
	"fmt"
	"io"
	"os"
	"path/filepath"
	"strconv"
	"strings"
)

// defaultMaster is the master a build registers with when none is given; build.sh sets it with -ldflags -X (the
// project's own master unless SH_RELAY_DEFAULT_MASTER names another), so a relay runs with no settings at all.
var defaultMaster = ""

type option struct {
	flag, env, def, help string
}

// The settings, by priority: the command line, the environment, the config file (KEY=VALUE lines with the
// environment's names), the default. The names are those of the Python agent, which this program replaces.
var options = []option{
	{"master", "SH_RELAY_MASTER", defaultMaster, "the master's URL, https://master.example.org (or the first argument); default: the build's"},
	{"key", "SH_RELAY_KEY", "", "the master's relay token (approved at once); empty or the enrollment key: waits for the admin's approval"},
	{"name", "SH_RELAY_NAME", "", "what players see; empty: \"Country, City\" by GeoIP, else the address"},
	{"region", "SH_RELAY_REGION", "", "a region id shared by several relays of one place"},
	{"turn-url", "SH_RELAY_TURN_URL", "", "turn:host:port players reach the relay at; empty: the address the master sees"},
	{"turn-port", "SH_RELAY_TURN_PORT", "3478", "the TURN and STUN port (UDP and TCP)"},
	{"stun", "SH_RELAY_STUN", "", "host:port the game pings; empty: the TURN address"},
	{"geoip-url", "SH_RELAY_GEOIP_URL", geoipDefault, "GeoIP services, space-separated, {ip} replaced; off: none"},
	{"state", "SH_RELAY_STATE", "relay-state.json", "the relay's id, token and secret (mode 0600); geoip.json beside it"},
	{"listen-ip", "SH_RELAY_LISTEN_IP", "", "addresses to listen on, comma-separated; empty: every IPv4 address"},
	{"external-ip", "SH_RELAY_EXTERNAL_IP", "", "the public IPv4 address announced for relayed ports; empty: from the TURN URL or the master"},
	{"min-port", "SH_RELAY_MIN_PORT", "49160", "the first relay port (UDP)"},
	{"max-port", "SH_RELAY_MAX_PORT", "49360", "the last relay port (UDP)"},
	{"user-quota", "SH_RELAY_USER_QUOTA", "12", "allocations of one player"},
	{"total-quota", "SH_RELAY_TOTAL_QUOTA", "1200", "allocations in all"},
	{"max-bps", "SH_RELAY_MAX_BPS", "262144", "bytes per second of one allocation"},
	{"total-bps", "SH_RELAY_TOTAL_BPS", "12500000", "bytes per second of all allocations together (0: no limit)"},
	{"realm", "SH_RELAY_REALM", "shpc-relay", "the TURN realm"},
	{"allow-peers", "SH_RELAY_ALLOW_PEERS", "", "private networks peers may be in (CIDRs), for a LAN test only"},
	{"tcp", "SH_RELAY_TCP", "1", "1: TURN over TCP on the same port too; 0: UDP only"},
	{"memory-mb", "SH_RELAY_MEMORY_MB", "48", "a soft memory limit for the Go runtime, in MiB (0: none)"},
}

// Config holds the settings by flag name.
type Config map[string]string

func (c Config) Int(name string) (int, error) {
	v, err := strconv.Atoi(strings.TrimSpace(c[name]))
	if err != nil || v < 0 {
		return 0, fmt.Errorf("--%s: %q is not a number", name, c[name])
	}
	return v, nil
}

func readConfigFile(path string) (map[string]string, error) {
	out := map[string]string{}
	f, err := os.Open(path)
	if err != nil {
		return out, err
	}
	defer f.Close()
	sc := bufio.NewScanner(f)
	for sc.Scan() {
		line := strings.TrimSpace(sc.Text())
		if line == "" || strings.HasPrefix(line, "#") {
			continue
		}
		key, value, ok := strings.Cut(line, "=")
		if !ok {
			continue
		}
		value = strings.TrimSpace(value)
		if len(value) >= 2 && (value[0] == '"' || value[0] == '\'') && value[len(value)-1] == value[0] {
			value = value[1 : len(value)-1]
		}
		out[strings.TrimSpace(key)] = value
	}
	return out, sc.Err()
}

// loadConfig reads the command line, the environment and the config file (--config, else relay.conf beside the
// program).
func loadConfig(args []string, getenv func(string) string, usage io.Writer) (Config, error) {
	fs := flag.NewFlagSet("shpc-relay", flag.ContinueOnError)
	fs.SetOutput(usage)
	given := map[string]*string{}
	for _, o := range options {
		given[o.flag] = fs.String(o.flag, "", fmt.Sprintf("%s (%s, default %q)", o.help, o.env, o.def))
	}
	configPath := fs.String("config", "", "a file of KEY=VALUE lines (default: relay.conf beside the program)")
	fs.Usage = func() {
		fmt.Fprintln(usage, "usage: shpc-relay [master URL] [options]  (docs/coop/relay.md)")
		fs.PrintDefaults()
	}
	positional := []string{}
	for {
		if err := fs.Parse(args); err != nil {
			return nil, err
		}
		if fs.NArg() == 0 {
			break
		}
		positional = append(positional, fs.Arg(0))
		args = fs.Args()[1:]
	}
	if len(positional) > 1 {
		return nil, fmt.Errorf("one master URL expected, got %q", positional)
	}
	path := *configPath
	explicit := path != ""
	if !explicit {
		if exe, err := os.Executable(); err == nil {
			path = filepath.Join(filepath.Dir(exe), "relay.conf")
		}
	}
	file, err := readConfigFile(path)
	if err != nil && explicit {
		return nil, fmt.Errorf("config %s: %w", path, err)
	}
	cfg := Config{}
	for _, o := range options {
		v := *given[o.flag]
		if v == "" && o.flag == "master" && len(positional) == 1 {
			v = positional[0]
		}
		for _, src := range []func(string) string{getenv, func(k string) string { return file[k] }} {
			if v == "" {
				v = src(o.env)
			}
			if v == "" && o.flag == "key" {
				v = src("SH_RELAY_ENROLL_KEY")
			}
		}
		if v == "" {
			v = o.def
		}
		cfg[o.flag] = v
	}
	return cfg, nil
}
