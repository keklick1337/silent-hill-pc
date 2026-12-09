package main

import (
	"crypto/hmac"
	"crypto/sha1" //nolint:gosec // the TURN REST credential scheme is defined with HMAC-SHA1
	"encoding/base64"
	"strconv"
	"strings"
	"sync"
	"time"

	"github.com/pion/turn/v4"
)

// Credentials checks the master's short-lived TURN credentials, the scheme of coturn's use-auth-secret: the user
// name is "<unix expiry>:<user>" (or the expiry alone), the password base64(HMAC-SHA1(secret, user name)).
type Credentials struct {
	mu     sync.RWMutex
	secret string
	now    func() time.Time
}

// NewCredentials starts without a secret: every request is refused until the master hands one out.
func NewCredentials() *Credentials {
	return &Credentials{now: time.Now}
}

// SetSecret replaces the shared secret; empty refuses everyone (a revoked relay).
func (c *Credentials) SetSecret(secret string) {
	c.mu.Lock()
	c.secret = secret
	c.mu.Unlock()
}

// Secret is the current shared secret.
func (c *Credentials) Secret() string {
	c.mu.RLock()
	defer c.mu.RUnlock()
	return c.secret
}

// Password is the password the master gives for a user name.
func Password(secret, username string) string {
	mac := hmac.New(sha1.New, []byte(secret))
	mac.Write([]byte(username))
	return base64.StdEncoding.EncodeToString(mac.Sum(nil))
}

// QuotaUser is the part of a user name quotas are counted by: after the colon, as coturn does.
func QuotaUser(username string) string {
	if i := strings.IndexByte(username, ':'); i >= 0 {
		return username[i+1:]
	}
	return username
}

// expiry is the time a user name stops being valid; false when it has no valid expiry.
func expiry(username string) (time.Time, bool) {
	stamp := username
	if i := strings.IndexByte(username, ':'); i >= 0 {
		stamp = username[:i]
	}
	if stamp == "" || len(stamp) > 12 {
		return time.Time{}, false
	}
	n, err := strconv.ParseInt(stamp, 10, 64)
	if err != nil || n <= 0 {
		return time.Time{}, false
	}
	return time.Unix(n, 0), true
}

// Key is pion's AuthHandler: the long-term key of a valid, unexpired user name.
func (c *Credentials) Key(username, realm string) ([]byte, bool) {
	secret := c.Secret()
	if secret == "" || len(username) > 200 {
		return nil, false
	}
	until, ok := expiry(username)
	if !ok || !c.now().Before(until) {
		return nil, false
	}
	return turn.GenerateAuthKey(username, realm, Password(secret, username)), true
}
