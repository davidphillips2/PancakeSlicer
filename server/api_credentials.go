package main

import (
	"context"
	"net"
	"net/http"
	"net/url"
	"strconv"
	"strings"
	"time"
)

type protocolHints struct {
	Protocol       string `json:"protocol" doc:"mqtt, moonraker, octoprint, prusalink, duet, repetier, sdcp, creality-ws, flashforge-tcp or none"`
	BaseURL        string `json:"base_url,omitempty"`
	WSURL          string `json:"ws_url,omitempty"`
	AuthType       string `json:"auth_type,omitempty" doc:"How to sign in: apikey, digest, password, access_code, token or none"`
	AuthHeader     string `json:"auth_header,omitempty" doc:"HTTP header that carries the secret"`
	MQTTHost       string `json:"mqtt_host,omitempty"`
	MQTTPort       int    `json:"mqtt_port,omitempty"`
	MQTTTLS        bool   `json:"mqtt_tls,omitempty"`
	MQTTUsername   string `json:"mqtt_username,omitempty"`
	MQTTPassword   string `json:"mqtt_password_field,omitempty" doc:"Name of the field in this response that holds the MQTT password"`
	ReportTopic    string `json:"mqtt_report_topic,omitempty"`
	RequestTopic   string `json:"mqtt_request_topic,omitempty"`
	FTPSHost       string `json:"ftps_host,omitempty"`
	FTPSPort       int    `json:"ftps_port,omitempty" doc:"Implicit TLS"`
	FTPSUsername   string `json:"ftps_username,omitempty"`
	TLSServerName  string `json:"tls_server_name,omitempty" doc:"Certificate common name to expect"`
	CameraPort     int    `json:"camera_port,omitempty"`
	CameraProtocol string `json:"camera_protocol,omitempty"`
	TCPPort        int    `json:"tcp_port,omitempty"`
	HTTPPort       int    `json:"http_port,omitempty"`
	GcodeExample   string `json:"gcode_example,omitempty" doc:"How the printer itself takes one raw command"`
	Note           string `json:"note,omitempty"`
}

type printerCredentials struct {
	Printer       string        `json:"printer"`
	ID            string        `json:"id"`
	Name          string        `json:"name"`
	Kind          string        `json:"kind"`
	Model         string        `json:"model,omitempty"`
	Host          string        `json:"host,omitempty"`
	Port          int           `json:"port,omitempty"`
	URL           string        `json:"url,omitempty"`
	Serial        string        `json:"serial,omitempty"`
	Slug          string        `json:"slug,omitempty"`
	Username      string        `json:"username,omitempty"`
	Auth          string        `json:"auth"`
	AccessCode    string        `json:"access_code,omitempty"`
	APIKey        string        `json:"api_key,omitempty"`
	Password      string        `json:"password,omitempty"`
	HasSecret     bool          `json:"has_secret"`
	TLS           string        `json:"tls,omitempty" doc:"system, pin, tofu or bambu-ca"`
	Fingerprint   string        `json:"fingerprint,omitempty" doc:"Pinned certificate SHA-256"`
	WebUI         string        `json:"web_ui,omitempty"`
	CameraURL     string        `json:"camera_url,omitempty" doc:"Direct camera address, with its login when it needs one"`
	CameraProxy   string        `json:"camera_proxy,omitempty" doc:"The same camera through PancakeSlicer"`
	RawGcode      bool          `json:"raw_gcode" doc:"Whether POST /printer-connections/{printer}/gcode works for this printer"`
	ProtocolHints protocolHints `json:"protocol_hints"`
}

func (s *Server) directLocal(r *http.Request) bool {
	return loopbackPeer(r) && loopbackHost(r.Host) && !forwarded(r) && loopbackHost(s.clientIP(r))
}

func (s *Server) holdsAdmin(r *http.Request) bool {
	token := requestToken(r)
	if token == nil {
		token = s.tokens.identify(r)
	}
	if token != nil {
		return token.allows("admin")
	}
	return !s.tokens.required() && s.directLocal(r)
}

func (p *PrinterConfig) hostPort() (string, int) {
	if p.URL == "" {
		return p.Host, map[string]int{"bambu-lan": 8883, "creality": 9999, "flashforge": 8899}[p.Kind]
	}
	u, err := url.Parse(p.URL)
	if err != nil {
		return "", 0
	}
	return u.Hostname(), int(urlPort(u))
}

func (p *PrinterConfig) credentials(secret string) printerCredentials {
	host, port := p.hostPort()
	_, raw := p.driver().(gcodeDriver)
	c := printerCredentials{Printer: p.Printer, ID: p.id, Name: p.Name, Kind: p.Kind, Model: p.model, Host: host, Port: port, URL: p.URL, Serial: p.Serial, Slug: p.Slug,
		Username: p.Username, Auth: "none", HasSecret: secret != "", TLS: p.TLS, Fingerprint: p.Fingerprint, WebUI: p.WebUI, RawGcode: raw}
	socket := func(scheme string, port int, path string) string {
		return scheme + "://" + net.JoinHostPort(host, strconv.Itoa(port)) + path
	}
	upgrade := func(path string) string {
		u, err := url.Parse(p.URL)
		if err != nil {
			return ""
		}
		u.Scheme = map[string]string{"http": "ws", "https": "wss"}[u.Scheme]
		return strings.TrimSuffix(u.String(), "/") + path
	}
	h := &c.ProtocolHints
	h.Protocol = "none"
	keyed := func(protocol string) {
		h.Protocol, h.BaseURL, h.AuthType = protocol, p.URL, "none"
		if secret != "" {
			c.Auth, c.APIKey, h.AuthType, h.AuthHeader = "apikey", secret, "apikey", "X-Api-Key"
		}
	}
	switch p.Kind {
	case "bambu-lan":
		c.Auth, c.AccessCode, c.Username = "access_code", secret, bambuUser
		*h = protocolHints{Protocol: "mqtt", AuthType: "access_code", MQTTHost: host, MQTTPort: 8883, MQTTTLS: true, MQTTUsername: bambuUser, MQTTPassword: "access_code",
			ReportTopic: "device/" + p.Serial + "/report", RequestTopic: "device/" + p.Serial + "/request",
			FTPSHost: host, FTPSPort: 990, FTPSUsername: bambuUser, TLSServerName: p.Serial,
			GcodeExample: `{"print":{"sequence_id":"1","command":"gcode_line","param":"M105\n"}}`,
			Note:         "Commands need LAN Only mode and Developer Mode. The certificate is signed by Bambu's printer CA, or pinned by fingerprint."}
		if cameras, err := p.driver().cameras(context.Background(), p); err == nil && len(cameras) > 0 {
			if cameras[0].Format == "mp4" {
				h.CameraPort, h.CameraProtocol = cameraRTSPPort, "rtsps"
				c.CameraURL = (&url.URL{Scheme: "rtsps", Host: net.JoinHostPort(host, strconv.Itoa(cameraRTSPPort)), User: url.UserPassword(bambuUser, secret), Path: "/streaming/live/1"}).String()
			} else {
				h.CameraPort, h.CameraProtocol = 6000, "bambu-jpeg-tls"
			}
		}
	case "moonraker":
		keyed("moonraker")
		h.WSURL, h.GcodeExample = upgrade("/websocket"), `POST /printer/gcode/script {"script":"M105"}`
	case "octoprint":
		keyed("octoprint")
		h.WSURL, h.GcodeExample = upgrade("/sockjs/websocket"), `POST /api/printer/command {"commands":["M105"]}`
	case "prusalink":
		keyed("prusalink")
		h.Note = "PrusaLink has no raw G-code endpoint. Its API covers status, jobs, files and storage under /api/v1."
		if p.Auth == "digest" {
			c.Auth, c.APIKey, c.Password, h.AuthType, h.AuthHeader = "digest", "", secret, "digest", "Authorization"
		}
	case "repetier":
		keyed("repetier")
		h.WSURL, h.GcodeExample = upgrade("/socket/"), "GET /printer/api/"+p.Slug+`?a=send&data={"cmd":"M105"}`
	case "duet":
		h.Protocol, h.BaseURL, h.AuthType, h.AuthHeader = "duet", p.URL, "password", "X-Session-Key"
		h.GcodeExample = "GET /rr_gcode?gcode=M105, then GET /rr_reply"
		h.Note = "Sign in with GET /rr_connect?password=..., then send the returned sessionKey in X-Session-Key. Boards without a password accept reprap."
		if secret != "" {
			c.Auth, c.Password = "password", secret
		}
	case "elegoolink":
		h.BaseURL = p.URL
		if elegooCC2(p) {
			c.Auth, c.AccessCode = "access_code", elegooToken(secret)
			h.Protocol, h.AuthType, h.AuthHeader = "elegoo-mqtt", "token", "X-Token"
			h.MQTTHost, h.MQTTPort, h.MQTTUsername, h.MQTTPassword = host, 1883, "elegoo", "access_code"
			h.Note = "The MQTT client registers on elegoo/<serial>/api_register first. The serial comes from GET /system/info."
		} else {
			h.Protocol, h.AuthType, h.WSURL = "sdcp", "none", socket("ws", 3030, "/websocket")
			h.Note = "SDCP takes numbered commands, not G-code."
		}
	case "creality":
		h.Protocol, h.AuthType, h.BaseURL, h.WSURL = "creality-ws", "none", "http://"+host, socket("ws", 9999, "/")
		h.GcodeExample = `{"method":"set","params":{"gcodeCmd":"M105"}}`
	case "flashforge":
		h.Protocol, h.AuthType, h.TCPPort, h.HTTPPort = "flashforge-tcp", "none", 8899, 8898
		h.BaseURL, h.GcodeExample = socket("http", 8898, ""), "~M105 over TCP port 8899, after ~M601 S1"
		if secret != "" {
			c.Auth, c.AccessCode, h.AuthType = "access_code", secret, "access_code"
			h.Note = "Port 8898 takes POSTed JSON with serialNumber and checkCode, which is the access_code here."
		}
	default:
		h.Note = "This connection hands files to an app on this computer, so there is no printer address to talk to."
	}
	return c
}

func (s *Server) printerCredentials(w http.ResponseWriter, r *http.Request) {
	w.Header().Set("Cache-Control", "no-store")
	if !s.holdsAdmin(r) {
		fail(w, 403, "credentials_need_admin")
		return
	}
	if !s.sends.enabled() {
		fail(w, 403, "printer_network_connections_disabled")
		return
	}
	key := r.PathValue("printer")
	p := s.sends.connectionFor(key)
	if p == nil {
		s.noPrinter(w, key, "printer_doesnt_have_network")
		return
	}
	secret, err := p.secret()
	if err != nil {
		fail(w, 409, "printer_store_conflict", err.Error())
		return
	}
	out := p.credentials(secret)
	ctx, cancel := context.WithTimeout(r.Context(), 3*time.Second)
	defer cancel()
	if cameras, err := s.sends.cameras.sources(ctx, p); err == nil && len(cameras) > 0 {
		out.CameraProxy = apiLink(w, r, "printer-connections", key, "camera", cameras[0].ID)
		if cameras[0].upstream != "" {
			out.CameraURL = cameras[0].upstream
		}
	}
	name := ""
	if token := requestToken(r); token != nil {
		name = token.Name
	}
	audit(map[string]any{"event": "printer_credentials_read", "printer": key, "kind": p.Kind, "client": s.clientIP(r), "token": name})
	writeJSON(w, 200, out)
}
