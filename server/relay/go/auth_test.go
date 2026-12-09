package main

import (
	"bytes"
	"testing"
	"time"

	"github.com/pion/turn/v4"
)

func TestPasswordMatchesTheMaster(t *testing.T) {
	// server/master/shmaster/store.py turn_credentials("secret", ...) for this user name.
	got := Password("secret", "1700000000:p-abc")
	if got != "sY9RtzS0tRhfQJQxlfYWPAMfMM0=" {
		t.Fatalf("password %s", got)
	}
}

func TestCredentials(t *testing.T) {
	c := NewCredentials()
	now := time.Unix(1_700_000_000, 0)
	c.now = func() time.Time { return now }
	user := "1700003600:p-abc"
	if _, ok := c.Key(user, "shpc-relay"); ok {
		t.Fatal("accepted without a secret")
	}
	c.SetSecret("secret")
	key, ok := c.Key(user, "shpc-relay")
	if !ok {
		t.Fatal("valid user name refused")
	}
	if want := turn.GenerateAuthKey(user, "shpc-relay", Password("secret", user)); !bytes.Equal(key, want) {
		t.Fatal("wrong key")
	}
	// A wrong password gives a different key: pion's integrity check fails.
	if bytes.Equal(key, turn.GenerateAuthKey(user, "shpc-relay", "guess")) {
		t.Fatal("key equals a guessed password's")
	}
	if _, ok := c.Key("1700000000:p-abc", "shpc-relay"); ok {
		t.Error("expired at this second, accepted")
	}
	if _, ok := c.Key("1699999999:p-abc", "shpc-relay"); ok {
		t.Error("expired accepted")
	}
	if _, ok := c.Key("1700003600", "shpc-relay"); !ok {
		t.Error("an expiry without a user refused")
	}
	for _, bad := range []string{"", ":p", "abc:p", "-5:p", "99999999999999:p", "1e9:p", " 1700003600:p"} {
		if _, ok := c.Key(bad, "shpc-relay"); ok {
			t.Errorf("%q accepted", bad)
		}
	}
	c.SetSecret("")
	if _, ok := c.Key(user, "shpc-relay"); ok {
		t.Error("accepted after the secret was cleared")
	}
	if QuotaUser("1700003600:p-abc") != "p-abc" || QuotaUser("1700003600") != "1700003600" {
		t.Error("quota user")
	}
}
