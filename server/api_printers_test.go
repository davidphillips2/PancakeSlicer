package main

import (
	"bufio"
	"bytes"
	"context"
	"encoding/json"
	"fmt"
	"io"
	"log"
	"net"
	"net/http"
	"net/http/httptest"
	"os"
	"path/filepath"
	"slices"
	"strings"
	"sync"
	"testing"
	"time"
)

const testSecret = "s3cret-printer-key"

type fakeKlipper struct {
	*fakeMoonraker
	console []moonrakerLine
	uploads []string
	hold    chan struct{}
}

func (f *fakeKlipper) ServeHTTP(w http.ResponseWriter, r *http.Request) {
	if r.Header.Get("X-Api-Key") != testSecret {
		http.Error(w, "no", 401)
		return
	}
	switch r.URL.Path {
	case "/server/info":
		io.WriteString(w, `{"result":{"klippy_state":"ready"}}`)
	case "/server/gcode_store":
		f.mu.Lock()
		defer f.mu.Unlock()
		json.NewEncoder(w).Encode(map[string]any{"result": map[string]any{"gcode_store": f.console}})
	case "/server/files/upload":
		_, header, _ := r.FormFile("file")
		f.mu.Lock()
		defer f.mu.Unlock()
		f.uploads = append(f.uploads, header.Filename)
		fmt.Fprintf(w, `{"print_started":%v}`, r.FormValue("print") == "true")
	case "/printer/gcode/script":
		raw, _ := io.ReadAll(r.Body)
		if strings.Contains(string(raw), "SLOW") {
			<-f.hold
			return
		}
		r.Body = io.NopCloser(bytes.NewReader(raw))
		f.fakeMoonraker.ServeHTTP(w, r)
		f.mu.Lock()
		defer f.mu.Unlock()
		at := float64(len(f.console) + 1)
		f.console = append(f.console, moonrakerLine{"M105", at, "command"}, moonrakerLine{"T:25.0 key " + testSecret, at + 0.5, "response"})
	default:
		f.fakeMoonraker.ServeHTTP(w, r)
	}
}

func (f *fakeKlipper) sent() []string {
	f.mu.Lock()
	defer f.mu.Unlock()
	return slices.Clone(f.scripts)
}

func (f *fakeKlipper) state(state string) {
	f.mu.Lock()
	defer f.mu.Unlock()
	f.status["print_stats"] = map[string]any{"state": state, "filename": "running.gcode"}
}

func printerTestServer(t *testing.T, extra ...storedPrinter) (*Server, http.Handler, *fakeKlipper) {
	t.Helper()
	host, policy := lanAddress(t)
	fake := &fakeKlipper{fakeMoonraker: qidiQ2Moonraker(), hold: make(chan struct{}), console: []moonrakerLine{{"old answer", 0.5, "response"}}}
	server := httptest.NewUnstartedServer(fake)
	server.Listener.Close()
	server.Listener = listenAt(t, net.JoinHostPort(host, "0"))
	server.Start()
	t.Cleanup(server.Close)
	dir := t.TempDir()
	connections := append([]storedPrinter{{ID: "00000000000000a1", Printer: "voron", Name: "Voron", Kind: "moonraker", URL: server.URL}}, extra...)
	raw, _ := json.Marshal(map[string]any{"connections": connections})
	os.WriteFile(filepath.Join(dir, "connections.json"), raw, 0600)
	for _, c := range connections {
		os.WriteFile(filepath.Join(dir, c.ID+".code"), []byte(testSecret+"\n"), 0600)
	}
	store, err := loadPrinterStore(dir, "", "", policy)
	if err != nil {
		t.Fatal(err)
	}
	s, handler := apiTestServer(t, func(c *Config) { c.PrinterStore, c.PrinterNetwork, c.BackgroundPrinters = store, "lan", true })
	return s, handler, fake
}

func mintTokens(t *testing.T, s *Server) map[string]string {
	t.Helper()
	admin, secret, err := s.tokens.create(nil, "admin", []string{"admin"}, false)
	if err != nil {
		t.Fatal(err)
	}
	out := map[string]string{"admin": secret}
	for _, scope := range []string{"read", "slice", "print"} {
		if _, out[scope], err = s.tokens.create(&admin, scope, []string{scope}, false); err != nil {
			t.Fatal(err)
		}
	}
	return out
}

const credentialsPath = "/api/v1/printer-connections/voron/credentials"

func TestOnlyAdminsReadCredentials(t *testing.T) {
	var logged lockedBuffer
	log.SetOutput(&logged)
	defer log.SetOutput(os.Stderr)
	s, handler, _ := printerTestServer(t)
	tokens := mintTokens(t, s)
	for _, scope := range []string{"read", "slice", "print"} {
		for _, method := range []string{"GET", "HEAD"} {
			if w := ask(t, handler, method, credentialsPath, "", tokens[scope]); w.Code != 403 || strings.Contains(w.Body.String(), testSecret) {
				t.Errorf("%s with %s scope: %d %s", method, scope, w.Code, w.Body)
			}
		}
	}
	if w := ask(t, handler, "GET", credentialsPath, "", ""); w.Code != 401 {
		t.Errorf("without a token: %d", w.Code)
	}
	ticket := answer(t, ask(t, handler, "POST", "/api/v1/tickets", "", tokens["admin"]), 201)["ticket"].(string)
	if w := ask(t, handler, "GET", credentialsPath+"?ticket="+ticket, "", ""); w.Code != 403 {
		t.Errorf("with an admin's ticket: %d", w.Code)
	}
	w := ask(t, handler, "GET", credentialsPath, "", tokens["admin"])
	out := answer(t, w, 200)
	if out["api_key"] != testSecret || out["auth"] != "apikey" || out["printer"] != "voron" || w.Header().Get("Cache-Control") != "no-store" {
		t.Errorf("%v %v", out, w.Header())
	}
	hints := out["protocol_hints"].(map[string]any)
	if hints["protocol"] != "moonraker" || hints["auth_header"] != "X-Api-Key" || !strings.HasPrefix(hints["ws_url"].(string), "ws://") || !strings.HasSuffix(hints["ws_url"].(string), "/websocket") || hints["base_url"] != out["url"] {
		t.Errorf("hints: %v", hints)
	}
	for _, op := range apiOperations() {
		if op.method != "get" || op.id == "getPrinterCredentials" || op.content == "text/event-stream" || op.id == "cameraStream" {
			continue
		}
		path := strings.NewReplacer("{printer}", "voron", "{id}", "voron", "{kind}", "printers", "{key}", "x", "{v}", "1", "{name}", "x", "{vendor}", "x", "{model}", "x").Replace(op.path)
		if w := ask(t, handler, "GET", "/api/v1"+path, "", tokens["admin"]); strings.Contains(w.Body.String(), testSecret) {
			t.Errorf("%s leaks the secret", op.path)
		}
	}
	if text := logged.String(); strings.Contains(text, testSecret) || !strings.Contains(text, "printer_credentials_read") {
		t.Errorf("log: %s", text)
	}
}

type lockedBuffer struct {
	mu sync.Mutex
	b  bytes.Buffer
}

func (l *lockedBuffer) Write(p []byte) (int, error) {
	l.mu.Lock()
	defer l.mu.Unlock()
	return l.b.Write(p)
}

func (l *lockedBuffer) String() string {
	l.mu.Lock()
	defer l.mu.Unlock()
	return l.b.String()
}

func TestCredentialsWithoutTokensStayOnTheServer(t *testing.T) {
	_, handler, _ := printerTestServer(t)
	answer(t, ask(t, handler, "GET", credentialsPath, "", ""), 200)
	for name, change := range map[string]func(*http.Request){
		"another machine":  func(r *http.Request) { r.RemoteAddr = "192.168.1.9:5555" },
		"a reverse proxy":  func(r *http.Request) { r.Header.Set("X-Forwarded-For", "203.0.113.9") },
		"another hostname": func(r *http.Request) { r.Host = "192.168.1.2" },
	} {
		r := httptest.NewRequest("GET", credentialsPath, nil)
		r.Host, r.RemoteAddr = "127.0.0.1", "127.0.0.1:5555"
		change(r)
		w := httptest.NewRecorder()
		handler.ServeHTTP(w, r)
		if w.Code < 400 || strings.Contains(w.Body.String(), testSecret) {
			t.Errorf("%s: %d %s", name, w.Code, w.Body)
		}
	}
}

func TestCredentialsForEveryKind(t *testing.T) {
	for _, row := range []struct {
		p    PrinterConfig
		want string
	}{
		{PrinterConfig{Kind: "bambu-lan", Host: "10.0.0.5", Serial: "0948AB", model: "Bambu Lab H2D"}, `{"auth":"access_code","access_code":"K","username":"bblp","port":8883,"camera_url":"rtsps://bblp:K@10.0.0.5:322/streaming/live/1",
			"protocol_hints":{"protocol":"mqtt","mqtt_host":"10.0.0.5","mqtt_port":8883,"mqtt_username":"bblp","ftps_port":990,"mqtt_request_topic":"device/0948AB/request","tls_server_name":"0948AB","camera_port":322}}`},
		{PrinterConfig{Kind: "bambu-lan", Host: "10.0.0.5", Serial: "0948AB", model: "Bambu Lab A1 mini"}, `{"camera_url":null,"protocol_hints":{"camera_port":6000,"camera_protocol":"bambu-jpeg-tls"}}`},
		{PrinterConfig{Kind: "moonraker", URL: "https://k.lan:7125"}, `{"auth":"apikey","api_key":"K","host":"k.lan","port":7125,"protocol_hints":{"base_url":"https://k.lan:7125","ws_url":"wss://k.lan:7125/websocket"}}`},
		{PrinterConfig{Kind: "octoprint", URL: "http://o.lan"}, `{"api_key":"K","port":80,"protocol_hints":{"auth_header":"X-Api-Key"}}`},
		{PrinterConfig{Kind: "prusalink", URL: "http://p.lan", Auth: "digest", Username: "maker"}, `{"auth":"digest","password":"K","api_key":null,"username":"maker","raw_gcode":false,"protocol_hints":{"auth_type":"digest","auth_header":"Authorization"}}`},
		{PrinterConfig{Kind: "prusalink", URL: "http://p.lan", Auth: "apikey"}, `{"auth":"apikey","api_key":"K","password":null}`},
		{PrinterConfig{Kind: "duet", URL: "http://d.lan"}, `{"auth":"password","password":"K","raw_gcode":true}`},
		{PrinterConfig{Kind: "repetier", URL: "http://r.lan:3344", Slug: "big"}, `{"api_key":"K","slug":"big","protocol_hints":{"ws_url":"ws://r.lan:3344/socket/"}}`},
		{PrinterConfig{Kind: "flashforge", Host: "10.0.0.6", Serial: "SNFF01"}, `{"access_code":"K","serial":"SNFF01","port":8899,"protocol_hints":{"tcp_port":8899,"http_port":8898}}`},
		{PrinterConfig{Kind: "creality", Host: "10.0.0.7"}, `{"auth":"none","port":9999,"protocol_hints":{"ws_url":"ws://10.0.0.7:9999/"}}`},
		{PrinterConfig{Kind: "elegoolink", URL: "http://e.lan", model: "Elegoo Centauri Carbon"}, `{"raw_gcode":false,"protocol_hints":{"protocol":"sdcp","ws_url":"ws://e.lan:3030/websocket"}}`},
		{PrinterConfig{Kind: "elegoolink", URL: "http://e.lan", model: "Elegoo Centauri Carbon 2"}, `{"access_code":"K","protocol_hints":{"protocol":"elegoo-mqtt","mqtt_port":1883}}`},
		{PrinterConfig{Kind: "bambu-connect"}, `{"auth":"none","protocol_hints":{"protocol":"none"}}`},
	} {
		raw, _ := json.Marshal(row.p.credentials("K"))
		var got, want map[string]any
		json.Unmarshal(raw, &got)
		if err := json.Unmarshal([]byte(row.want), &want); err != nil {
			t.Fatal(err)
		}
		var compare func(string, map[string]any, map[string]any)
		compare = func(at string, got, want map[string]any) {
			for key, value := range want {
				if nested, ok := value.(map[string]any); ok {
					compare(at+key+".", got[key].(map[string]any), nested)
				} else if got[key] != value {
					t.Errorf("%s %s%s = %v, want %v", row.p.Kind, at, key, got[key], value)
				}
			}
		}
		compare("", got, want)
	}
	for kind := range printerDrivers {
		if p := (&PrinterConfig{Kind: kind}).credentials(""); p.HasSecret || p.APIKey+p.Password != "" {
			t.Errorf("%s without a secret: %+v", kind, p)
		}
	}
}

func (p PrinterConfig) copyOf() *PrinterConfig { return &p }

func TestRawGcodeOnKlipper(t *testing.T) {
	s, handler, fake := printerTestServer(t, storedPrinter{ID: "00000000000000a2", Printer: "core one", Name: "Core One", Kind: "prusalink", URL: "http://192.0.2.9"})
	defer close(fake.hold)
	tokens := mintTokens(t, s)
	const path = "/api/v1/printer-connections/voron/gcode"
	for _, scope := range []string{"read", "slice"} {
		answer(t, ask(t, handler, "POST", path, `{"gcode":"M105"}`, tokens[scope]), 403)
	}
	out := answer(t, ask(t, handler, "POST", path, `{"gcode":"G28\r\n; a note\n\nM105"}`, tokens["print"]), 200)
	if fmt.Sprint(fake.sent()) != "[G28\nM105]" || out["state"] != "confirmed" || out["commands"] != 2.0 {
		t.Errorf("sent %q, %v", fake.sent(), out)
	}
	if fmt.Sprint(out["output"]) != "[T:25.0 key [redacted]]" {
		t.Errorf("output %v", out["output"])
	}
	answer(t, ask(t, handler, "POST", path, `{"commands":["SET_FAN_SPEED FAN=x SPEED=1"]}`, tokens["admin"]), 200)
	if out := answer(t, ask(t, handler, "POST", path, `{"gcode":"SLOW","wait_s":1}`, tokens["print"]), 200); out["state"] != "running" {
		t.Errorf("slow command: %v", out)
	}
	for _, body := range []string{``, `{}`, `{"gcode":"; only a note"}`, `{"gcode":"G28","commands":["G28"]}`, `{"gcode":"G28\u0000"}`, `{"gcode":"` + strings.Repeat(`G1\n`, 201) + `"}`} {
		answer(t, ask(t, handler, "POST", path, body, tokens["print"]), 400)
	}
	before := len(fake.sent())
	fake.state("printing")
	s.sends.hub.poke("voron")
	waitFor(t, func() bool { st, _ := s.sends.hub.current("voron"); return st.State == "printing" })
	if out := answer(t, ask(t, handler, "POST", path, `{"gcode":"G28"}`, tokens["print"]), 409); out["code"] != "gcode_printer_busy" || len(fake.sent()) != before {
		t.Errorf("while printing: %v", out)
	}
	answer(t, ask(t, handler, "POST", path, `{"gcode":"M112"}`, tokens["print"]), 200)
	answer(t, ask(t, handler, "POST", path, `{"gcode":"M220 S90","force":true}`, tokens["print"]), 200)
	if sent := fake.sent(); fmt.Sprint(sent[before:]) != "[M112 M220 S90]" {
		t.Errorf("sent %q", sent)
	}
	out = answer(t, ask(t, handler, "POST", "/api/v1/printer-connections/core%20one/gcode", `{"gcode":"G28"}`, tokens["print"]), 422)
	if out["code"] != "gcode_unsupported" || out["credentials_endpoint"] != "/api/v1/printer-connections/core%20one/credentials" {
		t.Errorf("PrusaLink: %v", out)
	}
	answer(t, ask(t, handler, "POST", "/api/v1/printer-connections/nobody/gcode", `{"gcode":"G28"}`, tokens["print"]), 404)
}

func waitFor(t *testing.T, ready func() bool) {
	t.Helper()
	for deadline := time.Now().Add(5 * time.Second); time.Now().Before(deadline); time.Sleep(10 * time.Millisecond) {
		if ready() {
			return
		}
	}
	t.Fatal("timed out")
}

func TestRawGcodeOnBambu(t *testing.T) {
	fake, post, _ := startFakeBambu(t, fmt.Sprintf(classicReport, 0), nil)
	code, body := post("gcode", `{"gcode":"M104 S200\nM105"}`)
	if code != 200 || !strings.Contains(body, `"state":"confirmed"`) {
		t.Fatalf("%d %s", code, body)
	}
	wantCommand(t, fake.last(t, "print"), `{"command":"gcode_line","param":"M104 S200\nM105\n"}`)
	fake.mu.Lock()
	fake.refuse = "mqtt message verify failed"
	fake.mu.Unlock()
	code, body = post("gcode", `{"gcode":"G28"}`)
	if code != 502 || !strings.Contains(body, "control_developer_mode") || !strings.Contains(body, "/api/printer-connections/p1/credentials") {
		t.Errorf("refused: %d %s", code, body)
	}
}

func TestRawGcodeOnOtherHosts(t *testing.T) {
	host, policy := lanAddress(t)
	var mu sync.Mutex
	seen := []string{}
	server := httptest.NewUnstartedServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		raw, _ := io.ReadAll(r.Body)
		mu.Lock()
		seen = append(seen, r.Method+" "+r.URL.Path+" "+r.URL.Query().Get("gcode")+r.URL.Query().Get("data")+string(raw))
		mu.Unlock()
		switch r.URL.Path {
		case "/rr_connect":
			io.WriteString(w, `{"err":0,"boardType":"duet3"}`)
		case "/rr_reply":
			io.WriteString(w, "T0:25.0\nok\n")
		case "/api/printer/command":
			w.WriteHeader(204)
		default:
			io.WriteString(w, `{}`)
		}
	}))
	server.Listener.Close()
	server.Listener = listenAt(t, net.JoinHostPort(host, "0"))
	server.Start()
	defer server.Close()
	last, stop := fakeSocketPrinter(t, net.JoinHostPort(host, "9999"), func(map[string]any) string { return `{"state":0}` })
	defer stop()
	console := listenAt(t, net.JoinHostPort(host, "8899"))
	defer console.Close()
	go func() {
		for {
			conn, err := console.Accept()
			if err != nil {
				return
			}
			go func() {
				defer conn.Close()
				lines := bufio.NewScanner(conn)
				for lines.Scan() {
					fmt.Fprintf(conn, "CMD %s Received.\r\nok\r\n", strings.TrimPrefix(lines.Text(), "~"))
				}
			}()
		}
	}()
	for _, row := range []struct {
		p                    PrinterConfig
		state, output, calls string
	}{
		{PrinterConfig{Kind: "octoprint", URL: server.URL}, "sent", "[]", `POST /api/printer/command {"commands":["G28","M105"]}`},
		{PrinterConfig{Kind: "duet", URL: server.URL}, "sent", "[T0:25.0 ok T0:25.0 ok]", "GET /rr_connect |GET /rr_gcode G28|GET /rr_reply |GET /rr_gcode M105|GET /rr_reply |GET /rr_disconnect "},
		{PrinterConfig{Kind: "repetier", URL: server.URL, Slug: "big"}, "sent", "[]", `GET /printer/api/big {"cmd":"G28"}|GET /printer/api/big {"cmd":"M105"}`},
		{PrinterConfig{Kind: "creality", Host: host}, "sent", "[]", ""},
		{PrinterConfig{Kind: "flashforge", Host: host}, "confirmed", "[CMD G28 Received. CMD M105 Received.]", ""},
	} {
		mu.Lock()
		seen = nil
		mu.Unlock()
		p := row.p.copyOf()
		p.hosts = policy
		reply, err := p.driver().(gcodeDriver).gcode(context.Background(), nil, p, "K", []string{"G28", "M105"})
		if err != nil {
			t.Errorf("%s: %v", p.Kind, err)
			continue
		}
		mu.Lock()
		calls := strings.Join(seen, "|")
		mu.Unlock()
		if string(reply.State) != row.state || fmt.Sprint(reply.Output) != row.output || calls != row.calls {
			t.Errorf("%s: %+v, calls %s", p.Kind, reply, calls)
		}
	}
	if fmt.Sprint(last()["params"]) != "map[gcodeCmd:M105]" {
		t.Errorf("creality got %v", last())
	}
}
