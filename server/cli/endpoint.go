package cli

import (
	"cmp"
	"encoding/json"
	"net"
	"net/netip"
	"net/url"
	"os"
	"path/filepath"
	"strings"
)

type Endpoint struct {
	URL     string            `json:"url"`
	Token   string            `json:"token,omitempty"`
	Headers map[string]string `json:"headers,omitempty"`
	Source  string            `json:"-"`
}

type session struct {
	URL    string   `json:"url"`
	Token  string   `json:"token"`
	PID    int      `json:"pid"`
	Scopes []string `json:"scopes"`
}

func configPath() (string, error) {
	dir, err := os.UserConfigDir()
	if err != nil {
		return "", err
	}
	return filepath.Join(dir, "pancakeslicer", "config.json"), nil
}

func saved() (Endpoint, bool) {
	path, err := configPath()
	if err != nil {
		return Endpoint{}, false
	}
	raw, err := os.ReadFile(path)
	var e Endpoint
	if err != nil || json.Unmarshal(raw, &e) != nil || strings.TrimSpace(e.URL) == "" {
		return Endpoint{}, false
	}
	return Endpoint{URL: trimURL(e.URL), Token: strings.TrimSpace(e.Token), Headers: e.Headers, Source: "saved"}, true
}

func sessionFiles() []string {
	if dir := os.Getenv("ORCA_DESKTOP_USER_DATA"); dir != "" {
		return []string{filepath.Join(dir, "desktop-session.json")}
	}
	dir, err := os.UserConfigDir()
	if err != nil {
		return nil
	}
	return []string{filepath.Join(dir, "pancakeslicer", "desktop-session.json"), filepath.Join(dir, "PancakeSlicer", "local-connection.json")}
}

func desktop() (session, bool) {
	for _, path := range sessionFiles() {
		raw, err := os.ReadFile(path)
		var s session
		if err != nil || json.Unmarshal(raw, &s) != nil || !processAlive(s.PID) {
			continue
		}
		if u, err := url.Parse(s.URL); err == nil && u.Scheme == "http" && loopback(u.Hostname()) {
			s.URL = trimURL(s.URL)
			return s, true
		}
	}
	return session{}, false
}

func loopback(host string) bool {
	ip, err := netip.ParseAddr(host)
	return host == "localhost" || err == nil && ip.Unmap().IsLoopback()
}

func trimURL(raw string) string { return strings.TrimRight(strings.TrimSpace(raw), "/") }

func defaultURL() string {
	host, port, err := net.SplitHostPort(os.Getenv("ORCA_WEB_LISTEN"))
	if err != nil || port == "" {
		return "http://127.0.0.1:8780"
	}
	switch host {
	case "", "0.0.0.0", "::", "[::]":
		host = "127.0.0.1"
	}
	base := strings.Trim(os.Getenv("ORCA_WEB_BASE_PATH"), "/")
	if base != "" {
		base = "/" + base
	}
	return "http://" + net.JoinHostPort(host, port) + base
}

func Resolve(explicitURL, explicitToken string) Endpoint {
	token := cmp.Or(strings.TrimSpace(explicitToken), strings.TrimSpace(os.Getenv("PANCAKE_TOKEN")))
	stored, haveSaved := saved()
	app, haveApp := desktop()
	found := Endpoint{URL: app.URL, Token: app.Token, Source: "desktop"}
	target, source := trimURL(explicitURL), "flag"
	if target == "" {
		target, source = trimURL(os.Getenv("PANCAKE_URL")), "env"
	}
	e := Endpoint{URL: target, Source: source}
	switch {
	case target == "desktop":
		e = found
	case target != "" && haveSaved && target == stored.URL:
		e.Token, e.Headers = stored.Token, stored.Headers
	case target != "" && haveApp && target == app.URL:
		e.Token = app.Token
	case target != "":
	case haveSaved:
		e = stored
	case haveApp:
		e = found
	default:
		e = Endpoint{URL: trimURL(defaultURL()), Source: "default"}
	}
	e.Token = cmp.Or(token, e.Token)
	return e
}

func (e Endpoint) hint() string {
	switch e.Source {
	case "saved":
		return " (saved by connect; run disconnect to forget it)"
	case "desktop":
		return " (the desktop app isn't running)"
	case "default":
		return " (open PancakeSlicer desktop, run connect URL, or set PANCAKE_URL)"
	}
	return ""
}
