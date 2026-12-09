package main

import (
	"encoding/json"
	"os"
	"strings"
	"time"
	"unicode"
)

// Free services without a key. ip-api.com gives country names but only over plain HTTP; ipinfo.io gives a country code
// over HTTPS. Only the relay's own public address is sent.
const geoipDefault = "http://ip-api.com/json/{ip}?fields=status,country,city,query https://ipinfo.io/{ip}/json"

const (
	geoipCacheFor = 30 * 24 * time.Hour
	geoipRetry    = 30 * time.Minute
	geoipTimeout  = 5 * time.Second
)

type geoipEntry struct {
	IP      string  `json:"ip"`
	Country string  `json:"country"`
	City    string  `json:"city"`
	Name    string  `json:"name"`
	When    float64 `json:"when"`
}

// cleanField makes a field of an untrusted answer printable and short.
func cleanField(v any, limit int) string {
	s, ok := v.(string)
	if !ok {
		return ""
	}
	s = strings.Map(func(r rune) rune {
		if unicode.IsPrint(r) {
			return r
		}
		return -1
	}, s)
	s = strings.Join(strings.Fields(s), " ")
	if r := []rune(s); len(r) > limit {
		s = string(r[:limit])
	}
	return s
}

// fetchJSON gets a JSON object; ok is false on any failure.
type fetchJSON func(url string, timeout time.Duration) (status int, body map[string]any)

// geoipLookup asks the services in turn about ip (the caller's own address when empty).
func geoipLookup(services, ip string, fetch fetchJSON) *geoipEntry {
	for _, tmpl := range strings.Fields(services) {
		url := tmpl
		if ip == "" {
			url = strings.ReplaceAll(url, "{ip}/", "")
		}
		url = strings.ReplaceAll(url, "{ip}", ip)
		code, body := fetch(url, geoipTimeout)
		if code != 200 || body == nil || body["status"] == "fail" {
			continue
		}
		country, city := cleanField(body["country"], 40), cleanField(body["city"], 40)
		if country == "" && city == "" {
			continue
		}
		seen := cleanField(body["query"], 64)
		if seen == "" {
			seen = cleanField(body["ip"], 64)
		}
		if seen == "" {
			seen = ip
		}
		return &geoipEntry{IP: seen, Country: country, City: city}
	}
	return nil
}

// geoipName is "Country, City" of this relay, from the cache file when it is fresh and of the same address; empty
// when unknown.
func geoipName(cache, services, ip string, fetch fetchJSON, now time.Time) string {
	if data, err := os.ReadFile(cache); err == nil {
		var kept geoipEntry
		if json.Unmarshal(data, &kept) == nil && kept.Name != "" && (ip == "" || kept.IP == ip) &&
			now.Sub(time.Unix(int64(kept.When), 0)) < geoipCacheFor {
			return kept.Name
		}
	}
	if strings.EqualFold(strings.TrimSpace(services), "off") {
		return ""
	}
	found := geoipLookup(services, ip, fetch)
	if found == nil {
		return ""
	}
	parts := []string{}
	for _, p := range []string{found.Country, found.City} {
		if p != "" {
			parts = append(parts, p)
		}
	}
	found.Name = strings.Join(parts, ", ")
	found.When = float64(now.Unix())
	if data, err := json.Marshal(found); err == nil {
		_ = writePrivate(cache, data)
	}
	return found.Name
}
