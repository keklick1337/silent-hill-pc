package main

import (
	"bytes"
	"context"
	"encoding/json"
	"fmt"
	"io"
	"net"
	"net/http"
	"os"
	"path/filepath"
	"strings"
	"time"
)

// State is what the relay keeps between starts (mode 0600): its id and token at the master, the address the master
// saw, and the TURN secret, so that a restart while the master is down goes on accepting the credentials it issued.
type State struct {
	ID         string `json:"id"`
	Token      string `json:"token"`
	PublicIP   string `json:"public_ip"`
	TurnSecret string `json:"turn_secret,omitempty"`
}

// Registration is what the master's /api/v1/relays/register takes.
type Registration struct {
	Key      string
	Name     string
	Region   string
	TurnURL  string
	TurnPort int
	Stun     string
}

// Agent talks to the master: registration, heartbeats, registering again when the master forgot the relay.
type Agent struct {
	Master    string
	StatePath string
	State     State
	Creds     *Credentials
	Load      func() (allocations, users int)
	Fetch     func(method, url, token string, body any, timeout time.Duration) (int, map[string]any)
	Rename    string // a display name to send with the next heartbeat
	// An outage and a refusal are logged once each, not at every try.
	failing bool
	refused bool
	Log     func(format string, args ...any)
}

// NewAgent loads the saved state; a saved secret is used at once.
func NewAgent(master, statePath string, creds *Credentials) *Agent {
	a := &Agent{Master: strings.TrimRight(master, "/"), StatePath: statePath, Creds: creds, Fetch: httpJSON,
		Log: logf, Load: func() (int, int) { return 0, 0 }}
	if data, err := os.ReadFile(statePath); err == nil {
		if json.Unmarshal(data, &a.State) != nil {
			a.State = State{}
		}
	}
	if a.State.TurnSecret != "" {
		creds.SetSecret(a.State.TurnSecret)
	}
	return a
}

func (a *Agent) save() {
	data, _ := json.Marshal(a.State)
	if err := writePrivate(a.StatePath, data); err != nil {
		a.Log("cannot write %s: %v", a.StatePath, err)
	}
}

func (a *Agent) setSecret(secret, state string) {
	if secret == a.Creds.Secret() && secret == a.State.TurnSecret {
		return
	}
	a.Creds.SetSecret(secret)
	a.State.TurnSecret = secret
	a.save()
	if secret != "" {
		a.Log("%s: secret set", state)
	} else {
		a.Log("%s: secret cleared, no credentials accepted", state)
	}
}

func str(m map[string]any, key string) string {
	s, _ := m[key].(string)
	return s
}

// Register registers the relay unless it has a token already; false when the master refused or did not answer.
func (a *Agent) Register(r Registration) bool {
	if a.State.Token != "" {
		return true
	}
	code, body := a.Fetch("POST", a.Master+"/api/v1/relays/register", "", map[string]any{
		"enroll_key": r.Key, "name": r.Name, "region": r.Region, "region_name": "", "turn_url": r.TurnURL,
		"turn_port": r.TurnPort, "stun": r.Stun,
	}, 10*time.Second)
	if code != 200 {
		why := "master unreachable"
		if code != 0 {
			why = fmt.Sprint(body["detail"])
		}
		a.Log("registration refused (%d): %s", code, why)
		return false
	}
	a.State = State{ID: str(body, "id"), Token: str(body, "token"), PublicIP: str(body, "public_ip"),
		TurnSecret: a.State.TurnSecret}
	a.save()
	a.Log("registered as %s (%s, %s): %s", a.State.ID, str(body, "name"), str(body, "turn_url"), str(body, "state"))
	if s := str(body, "turn_secret"); s != "" {
		a.setSecret(s, str(body, "state"))
	}
	if str(body, "state") == "pending" {
		a.Log("waiting for the master's admin to approve relay %s; players get it once approved", a.State.ID)
	}
	return true
}

// Report sends one heartbeat and gives the time until the next.
func (a *Agent) Report() time.Duration {
	allocations, users := a.Load()
	out := map[string]any{"load": allocations, "sessions": users}
	if a.Rename != "" {
		out["name"] = a.Rename
	}
	code, body := a.Fetch("POST", a.Master+"/api/v1/relays/heartbeat", a.State.Token, out, 10*time.Second)
	switch code {
	case 200:
		a.refused = false
		if a.failing {
			a.failing = false
			a.Log("the master answers again")
		}
		if a.Rename != "" && str(body, "name") == a.Rename {
			a.Rename = ""
		}
		a.setSecret(str(body, "turn_secret"), str(body, "state"))
		every, _ := body["every_s"].(float64)
		if every == 0 {
			every = 30
		}
		return time.Duration(min(max(every, 5), 300)) * time.Second
	case 401:
		// Forgotten (the master's database is new): the secret stays until the new registration answers.
		a.Log("the master does not know this relay any more: registering again")
		a.State = State{TurnSecret: a.State.TurnSecret}
		a.save()
		return time.Second
	case 403:
		if !a.refused {
			a.refused = true
			a.Log("the master refuses this relay (%v)", body["detail"])
		}
		a.setSecret("", fmt.Sprint(body["detail"]))
		return time.Minute
	}
	if !a.failing {
		// Logged once per outage: a master down for hours must not fill the log.
		a.failing = true
		a.Log("master unreachable or failing (%d): trying again every 15 s", code)
	}
	return 15 * time.Second
}

// The relays' sockets are IPv4, so the master must see the relay's IPv4 address.
var httpClient = &http.Client{Transport: &http.Transport{
	DialContext: func(ctx context.Context, _, addr string) (net.Conn, error) {
		return (&net.Dialer{Timeout: 10 * time.Second}).DialContext(ctx, "tcp4", addr)
	},
	TLSHandshakeTimeout: 10 * time.Second,
	MaxIdleConns:        2,
	IdleConnTimeout:     90 * time.Second,
	Proxy:               http.ProxyFromEnvironment,
}}

// httpJSON makes a JSON request; (0, nil) when nothing answered.
func httpJSON(method, url, token string, body any, timeout time.Duration) (int, map[string]any) {
	var reader io.Reader
	if body != nil {
		data, err := json.Marshal(body)
		if err != nil {
			return 0, nil
		}
		reader = bytes.NewReader(data)
	}
	ctx, cancel := context.WithTimeout(context.Background(), timeout)
	defer cancel()
	req, err := http.NewRequestWithContext(ctx, method, url, reader)
	if err != nil {
		return 0, nil
	}
	req.Header.Set("User-Agent", "shpc-relay")
	if body != nil {
		req.Header.Set("Content-Type", "application/json")
	}
	if token != "" {
		req.Header.Set("Authorization", "Bearer "+token)
	}
	resp, err := httpClient.Do(req)
	if err != nil {
		return 0, nil
	}
	defer resp.Body.Close()
	out := map[string]any{}
	data, _ := io.ReadAll(io.LimitReader(resp.Body, 65536))
	_ = json.Unmarshal(data, &out)
	return resp.StatusCode, out
}

func geoipFetch(url string, timeout time.Duration) (int, map[string]any) {
	return httpJSON("GET", url, "", nil, timeout)
}

// writePrivate replaces a file atomically, readable by the owner only.
func writePrivate(path string, data []byte) error {
	tmp, err := os.CreateTemp(filepath.Dir(path), "."+filepath.Base(path)+".*")
	if err != nil {
		return err
	}
	defer os.Remove(tmp.Name())
	if err := tmp.Chmod(0o600); err != nil {
		tmp.Close()
		return err
	}
	if _, err := tmp.Write(data); err != nil {
		tmp.Close()
		return err
	}
	if err := tmp.Close(); err != nil {
		return err
	}
	return os.Rename(tmp.Name(), path)
}
