package main

import (
	"encoding/json"
	"io"
	"net/http"
	"net/http/httptest"
	"os"
	"path/filepath"
	"strings"
	"sync"
	"testing"
	"time"
)

// fakeMaster answers like server/master: register gives a token and, with the relay token, the secret at once;
// heartbeat answers 401 for unknown tokens, 403 when revoked.
type fakeMaster struct {
	mu       sync.Mutex
	tokens   map[string]string // token -> state
	names    map[string]string
	lastBeat map[string]any
	n        int
}

func (m *fakeMaster) ServeHTTP(w http.ResponseWriter, r *http.Request) {
	m.mu.Lock()
	defer m.mu.Unlock()
	var body map[string]any
	data, _ := io.ReadAll(r.Body)
	_ = json.Unmarshal(data, &body)
	reply := func(code int, v any) {
		w.WriteHeader(code)
		_ = json.NewEncoder(w).Encode(v)
	}
	switch r.URL.Path {
	case "/api/v1/relays/register":
		state := map[string]string{"own": "approved", "enr": "pending"}[body["enroll_key"].(string)]
		if state == "" {
			reply(403, map[string]any{"detail": "wrong enrollment key"})
			return
		}
		m.n++
		token := "tok" + string(rune('0'+m.n))
		m.tokens[token] = state
		m.names[token], _ = body["name"].(string)
		secret := ""
		if state == "approved" {
			secret = "secret-of-the-relay"
		}
		reply(200, map[string]any{"id": "r-00000000000" + string(rune('0'+m.n)), "name": body["name"],
			"turn_url": "turn:198.51.100.7:3478", "stun": "198.51.100.7:3478", "public_ip": "198.51.100.7",
			"token": token, "turn_secret": secret, "state": state})
	case "/api/v1/relays/heartbeat":
		token := strings.TrimPrefix(r.Header.Get("Authorization"), "Bearer ")
		state, ok := m.tokens[token]
		if !ok {
			reply(401, map[string]any{"detail": "unknown relay token"})
			return
		}
		if state == "revoked" {
			reply(403, map[string]any{"detail": "revoked"})
			return
		}
		m.lastBeat = body
		if n, _ := body["name"].(string); n != "" {
			m.names[token] = n
		}
		var secret any
		if state == "approved" {
			secret = "secret-of-the-relay"
		}
		reply(200, map[string]any{"id": "r", "name": m.names[token], "state": state, "turn_secret": secret,
			"every_s": 30})
	default:
		reply(404, map[string]any{})
	}
}

func TestAgentLifecycle(t *testing.T) {
	m := &fakeMaster{tokens: map[string]string{}, names: map[string]string{}}
	ts := httptest.NewServer(m)
	defer ts.Close()
	dir := t.TempDir()
	statePath := filepath.Join(dir, "relay-state.json")
	creds := NewCredentials()
	a := NewAgent(ts.URL+"/", statePath, creds)
	a.Log = t.Logf
	a.Load = func() (int, int) { return 7, 2 }

	if a.Register(Registration{Key: "wrong"}) {
		t.Fatal("registered with a wrong key")
	}
	if !a.Register(Registration{Key: "own", Name: "Germany, Berlin", TurnPort: 3478}) {
		t.Fatal("registration failed")
	}
	if creds.Secret() != "secret-of-the-relay" {
		t.Fatal("no secret after a pre-approved registration")
	}
	if st, _ := os.Stat(statePath); st.Mode().Perm() != 0o600 {
		t.Errorf("state file mode %v", st.Mode().Perm())
	}
	if d := a.Report(); d != 30*time.Second {
		t.Errorf("next report in %v", d)
	}
	if m.lastBeat["load"].(float64) != 7 || m.lastBeat["sessions"].(float64) != 2 {
		t.Errorf("heartbeat %v", m.lastBeat)
	}

	// A restart while the master is down keeps the saved token and secret.
	down := NewAgent("http://127.0.0.1:1", statePath, NewCredentials())
	down.Log = t.Logf
	if down.Creds.Secret() != "secret-of-the-relay" || !down.Register(Registration{Key: "own"}) {
		t.Fatal("saved state not used")
	}
	if d := down.Report(); d != 15*time.Second || down.Creds.Secret() == "" {
		t.Errorf("unreachable master: %v, secret %q", d, down.Creds.Secret())
	}

	// Rename after a late GeoIP answer: sent until the master shows it.
	a.Rename = "Germany, Hamburg"
	a.Report()
	if a.Rename != "" || m.names[a.State.Token] != "Germany, Hamburg" {
		t.Error("rename not sent")
	}

	// The master lost its database: 401, register again, the secret is kept meanwhile.
	m.mu.Lock()
	m.tokens = map[string]string{}
	m.mu.Unlock()
	if d := a.Report(); d != time.Second || a.State.Token != "" || creds.Secret() == "" {
		t.Fatalf("after 401: %v token %q secret %q", d, a.State.Token, creds.Secret())
	}
	if !a.Register(Registration{Key: "own"}) || a.State.Token == "" {
		t.Fatal("registering again failed")
	}

	// Revoked: the secret is cleared, also in the state file.
	m.mu.Lock()
	m.tokens[a.State.Token] = "revoked"
	m.mu.Unlock()
	if d := a.Report(); d != time.Minute || creds.Secret() != "" {
		t.Errorf("revoked: %v secret %q", d, creds.Secret())
	}
	if NewAgent(ts.URL, statePath, NewCredentials()).Creds.Secret() != "" {
		t.Error("revoked secret still saved")
	}
}

func TestPendingRelayHasNoSecret(t *testing.T) {
	m := &fakeMaster{tokens: map[string]string{}, names: map[string]string{}}
	ts := httptest.NewServer(m)
	defer ts.Close()
	a := NewAgent(ts.URL, filepath.Join(t.TempDir(), "s.json"), NewCredentials())
	a.Log = t.Logf
	if !a.Register(Registration{Key: "enr"}) || a.Creds.Secret() != "" {
		t.Fatal("pending relay")
	}
	a.Report()
	if a.Creds.Secret() != "" {
		t.Error("pending relay got a secret")
	}
}

func TestGeoIP(t *testing.T) {
	dir := t.TempDir()
	cache := filepath.Join(dir, "geoip.json")
	calls := 0
	answers := map[string]map[string]any{
		"http://a/203.0.113.9": {"status": "fail"},
		"http://b/203.0.113.9": {"country": "Germany\x07 ", "city": "  Frankfurt   am Main", "ip": "203.0.113.9"},
	}
	fetch := func(url string, _ time.Duration) (int, map[string]any) {
		calls++
		if a, ok := answers[url]; ok {
			return 200, a
		}
		return 0, nil
	}
	now := time.Unix(1_700_000_000, 0)
	if got := geoipName(cache, "http://a/{ip} http://b/{ip}", "203.0.113.9", fetch, now); got != "Germany, Frankfurt am Main" {
		t.Fatalf("name %q", got)
	}
	calls = 0
	if got := geoipName(cache, "http://a/{ip}", "203.0.113.9", fetch, now.Add(time.Hour)); got == "" || calls != 0 {
		t.Error("cache not used")
	}
	if got := geoipName(cache, "off", "203.0.113.10", fetch, now); got != "" {
		t.Error("another address used the cache, or off made a lookup")
	}
	if got := geoipName(filepath.Join(dir, "none.json"), "http://down/{ip}", "", fetch, now); got != "" {
		t.Errorf("no network gave %q", got)
	}
	// Without an address the services are asked about the caller: "{ip}/" disappears.
	var asked string
	geoipLookup("https://ipinfo.io/{ip}/json", "", func(url string, _ time.Duration) (int, map[string]any) {
		asked = url
		return 0, nil
	})
	if asked != "https://ipinfo.io/json" {
		t.Errorf("asked %s", asked)
	}
}

func TestConfigPriority(t *testing.T) {
	dir := t.TempDir()
	file := filepath.Join(dir, "relay.conf")
	_ = os.WriteFile(file, []byte("# comment\nSH_RELAY_NAME=\"From file\"\nSH_RELAY_ENROLL_KEY=filekey\n"+
		"SH_RELAY_MIN_PORT=50000\nSH_RELAY_REGION=file\n"), 0o600)
	env := map[string]string{"SH_RELAY_REGION": "env", "SH_RELAY_TURN_PORT": "3490"}
	cfg, err := loadConfig([]string{"https://m.example", "--config", file, "--region", "cli"},
		func(k string) string { return env[k] }, io.Discard)
	if err != nil {
		t.Fatal(err)
	}
	want := map[string]string{"master": "https://m.example", "region": "cli", "name": "From file", "key": "filekey",
		"turn-port": "3490", "min-port": "50000", "max-port": "49360", "realm": "shpc-relay", "geoip-url": geoipDefault}
	for k, v := range want {
		if cfg[k] != v {
			t.Errorf("%s = %q, want %q", k, cfg[k], v)
		}
	}
	if _, err := loadConfig([]string{"--config", filepath.Join(dir, "missing")}, func(string) string { return "" },
		io.Discard); err == nil {
		t.Error("a missing explicit config accepted")
	}
	if ip, err := relayIPv4(Config{"turn-url": "turn:203.0.113.5:3478"}, "198.51.100.1"); err != nil ||
		ip.String() != "203.0.113.5" {
		t.Errorf("relay ip %v %v", ip, err)
	}
	if _, err := relayIPv4(Config{}, "2001:db8::1"); err == nil {
		t.Error("an IPv6 relay address accepted")
	}
	if turnHostIP("turn:relay.example.org:3478") != "" || turnHostIP("turn:[2001:db8::1]:3478") != "2001:db8::1" {
		t.Error("turnHostIP")
	}
}
