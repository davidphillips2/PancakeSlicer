package main

import (
	"bufio"
	"bytes"
	"context"
	"encoding/base64"
	"encoding/json"
	"fmt"
	"image"
	"image/color"
	"image/jpeg"
	"io"
	"net"
	"net/http"
	"net/http/httptest"
	"net/netip"
	"os"
	"os/exec"
	"path/filepath"
	"slices"
	"sort"
	"strings"
	"sync"
	"testing"
	"time"

	"github.com/OrcaSlicer/OrcaSlicer/server/resolve"
)

const mcpTestSecret = "moonraker-secret-key"

type mcpRig struct {
	server  *httptest.Server
	old     *httptest.Server
	printer *fakeMoonraker
	inner   http.Handler
}

func mcpTestPicture(width, height int) []byte {
	picture := image.NewRGBA(image.Rect(0, 0, width, height))
	for y := range height {
		for x := range width {
			picture.SetRGBA(x, y, color.RGBA{uint8(x), uint8(y), 90, 255})
		}
	}
	var out bytes.Buffer
	jpeg.Encode(&out, picture, nil)
	return out.Bytes()
}

func mcpTestListen(t testing.TB) (net.Listener, *hostPolicy) {
	addrs, _ := net.InterfaceAddrs()
	for _, addr := range addrs {
		if n, ok := addr.(*net.IPNet); ok && n.IP.To4() != nil && n.IP.IsPrivate() {
			if l, err := net.Listen("tcp", net.JoinHostPort(n.IP.String(), "0")); err == nil {
				return l, &hostPolicy{prefixes: []netip.Prefix{netip.MustParsePrefix(n.IP.String() + "/32")}}
			}
		}
	}
	t.Skip("no private IPv4 address to listen on")
	return nil, nil
}

func newMCPRig(t testing.TB) *mcpRig {
	t.Helper()
	rig := &mcpRig{printer: qidiQ2Moonraker()}
	rig.printer.objects = append(rig.printer.objects, "gcode_macro CLEAN_NOZZLE")
	photo := mcpTestPicture(2000, 1000)
	fake := httptest.NewUnstartedServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		switch r.URL.Path {
		case "/server/webcams/list":
			fmt.Fprint(w, `{"result":{"webcams":[{"name":"plate","enabled":true,"stream_url":"/shot.jpg","snapshot_url":"/shot.jpg","service":"mjpegstreamer"}]}}`)
		case "/shot.jpg":
			w.Header().Set("Content-Type", "image/jpeg")
			w.Write(photo)
		default:
			rig.printer.ServeHTTP(w, r)
		}
	}))
	listener, policy := mcpTestListen(t)
	fake.Listener.Close()
	fake.Listener = listener
	fake.Start()
	t.Cleanup(fake.Close)
	data := t.TempDir()
	store := &printerStore{dir: filepath.Join(data, "printers"), hosts: policy}
	if err := os.MkdirAll(store.dir, 0o700); err != nil {
		t.Fatal(err)
	}
	for i, name := range []string{"Workshop Q2", "Office Q2"} {
		id := fmt.Sprintf("%016x", i+1)
		code := filepath.Join(store.dir, id+".code")
		if err := os.WriteFile(code, []byte(mcpTestSecret+"\n"), 0o600); err != nil {
			t.Fatal(err)
		}
		store.printers = append(store.printers, &PrinterConfig{Printer: fmt.Sprintf("profile:q%d", i+1), Name: name, Kind: "moonraker", URL: fake.URL, CredentialFile: code, id: id, hosts: policy})
	}
	cfg := Config{DataDir: data, JobRoot: t.TempDir(), Listen: "127.0.0.1:0", MaxJobs: 1, MaxQueue: 4, MaxUploadSize: 1 << 20, UploadMinRate: 4096, SubmitBurst: 1, UploadCacheMB: 64, PrinterStore: store,
		CameraTimeout: 10 * time.Second, PrinterTimeout: 5 * time.Second, Options: cacheResponse([]byte(`{"brim_width":{"type":"Float","label":"Brim width"},"wall_loops":{"type":"Int","label":"Wall loops"}}`))}
	jobs, err := NewJobManager(cfg)
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(jobs.Shutdown)
	handler, stop := NewServer(cfg, jobs, &resolve.Catalog{})
	t.Cleanup(func() { stop(context.Background()) })
	rig.inner = handler
	rig.server = httptest.NewServer(handler)
	t.Cleanup(rig.server.Close)
	rig.old = httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		if r.URL.Path == "/mcp" {
			w.WriteHeader(405)
			return
		}
		handler.ServeHTTP(w, r)
	}))
	t.Cleanup(rig.old.Close)
	return rig
}

type mcpTalk func(method string, params any) json.RawMessage

func (rig *mcpRig) overHTTP(t testing.TB, token string) mcpTalk {
	return func(method string, params any) json.RawMessage {
		t.Helper()
		status, raw := rig.post(t, token, map[string]any{"jsonrpc": "2.0", "id": 1, "method": method, "params": params}, nil)
		if status != 200 {
			t.Fatalf("%s: HTTP %d %s", method, status, raw)
		}
		return raw
	}
}

func (rig *mcpRig) post(t testing.TB, token string, body any, headers map[string]string) (int, []byte) {
	t.Helper()
	raw, ok := body.(string)
	if !ok {
		encoded, _ := json.Marshal(body)
		raw = string(encoded)
	}
	req, _ := http.NewRequest("POST", rig.server.URL+"/mcp", strings.NewReader(raw))
	req.Header.Set("Accept", "application/json, text/event-stream")
	if token != "" {
		req.Header.Set("Authorization", "Bearer "+token)
	}
	for k, v := range headers {
		req.Header.Set(k, v)
	}
	resp, err := http.DefaultClient.Do(req)
	if err != nil {
		t.Fatal(err)
	}
	defer resp.Body.Close()
	out, _ := io.ReadAll(resp.Body)
	return resp.StatusCode, out
}

func mcpOverStdio(t testing.TB, base, token string) mcpTalk {
	t.Helper()
	input, toServer := io.Pipe()
	fromServer, output := io.Pipe()
	m := &mcpServer{endpoint: func() mcpEndpoint { return mcpEndpoint{url: base, token: token} }}
	done := make(chan struct{})
	go func() {
		defer close(done)
		m.serve(input, output)
		output.Close()
	}()
	t.Cleanup(func() {
		toServer.Close()
		fromServer.Close()
		<-done
	})
	reader := bufio.NewReader(fromServer)
	return func(method string, params any) json.RawMessage {
		t.Helper()
		raw, _ := json.Marshal(map[string]any{"jsonrpc": "2.0", "id": 1, "method": method, "params": params})
		if _, err := toServer.Write(append(raw, '\n')); err != nil {
			t.Fatal(err)
		}
		line, err := reader.ReadBytes('\n')
		if err != nil {
			t.Fatal(err)
		}
		return line
	}
}

type mcpReply struct {
	mcpCallResult
	fields map[string]any
}

func (talk mcpTalk) tool(t testing.TB, name string, args map[string]any) mcpReply {
	t.Helper()
	var reply struct {
		Result mcpCallResult `json:"result"`
		Error  *mcpError     `json:"error"`
	}
	raw := talk("tools/call", map[string]any{"name": name, "arguments": args})
	if err := json.Unmarshal(raw, &reply); err != nil || reply.Error != nil || len(reply.Result.Content) == 0 {
		t.Fatalf("%s: %s", name, raw)
	}
	out := mcpReply{mcpCallResult: reply.Result}
	_ = json.Unmarshal([]byte(reply.Result.Content[0].Text), &out.fields)
	return out
}

func (talk mcpTalk) works(t testing.TB, name string, args map[string]any) mcpReply {
	t.Helper()
	out := talk.tool(t, name, args)
	if out.IsError {
		t.Fatalf("%s %v failed: %s", name, args, out.Content[0].Text)
	}
	return out
}

func (talk mcpTalk) fails(t testing.TB, name string, args map[string]any, code, next string) mcpReply {
	t.Helper()
	out := talk.tool(t, name, args)
	hint, _ := out.fields["next"].(string)
	if !out.IsError || out.fields["code"] != code || !strings.Contains(hint, next) {
		t.Fatalf("%s %v = %s, want code %s and a next step with %q", name, args, out.Content[0].Text, code, next)
	}
	return out
}

func (rig *mcpRig) everywhere(t *testing.T, check func(t *testing.T, talk mcpTalk)) {
	t.Run("http", func(t *testing.T) { check(t, rig.overHTTP(t, "")) })
	t.Run("stdio", func(t *testing.T) { check(t, mcpOverStdio(t, rig.server.URL, "")) })
	t.Run("stdio to a server without mcp", func(t *testing.T) { check(t, mcpOverStdio(t, rig.old.URL, "")) })
}

func TestMCPToolSchemas(t *testing.T) {
	seen := map[string]bool{}
	for _, tool := range mcpTools() {
		if seen[tool.Name] || tool.Name == "" || tool.Text == "" || tool.run == nil {
			t.Errorf("tool %q is a duplicate or incomplete", tool.Name)
		}
		seen[tool.Name] = true
		args := map[string]bool{}
		for _, a := range tool.args {
			if args[a.name] || a.kind == "" {
				t.Errorf("%s: argument %q is a duplicate or has no type", tool.Name, a.name)
			}
			args[a.name] = true
		}
	}
	for _, name := range []string{"fleet_overview", "printer_credentials", "camera_snapshot", "slice_model", "slice_render", "workspace", "print_queue", "reprints", "projects", "library", "settings", "tokens", "api"} {
		if !seen[name] {
			t.Errorf("no %s tool", name)
		}
	}
	local, remote := mcpToolList(true), mcpToolList(false)
	t.Logf("%d tools, tools/list %d bytes over stdio, %d over HTTP", len(seen), len(local), len(remote))
	if len(local) > 25000 {
		t.Errorf("tools/list grew to %d bytes", len(local))
	}
	if !bytes.Contains(local, []byte(`"file_path"`)) || bytes.Contains(remote, []byte(`"file_path"`)) || bytes.Contains(remote, []byte(`"output_path"`)) {
		t.Error("only the stdio server can offer local files")
	}
}

func TestMCPProtocol(t *testing.T) {
	rig := newMCPRig(t)
	rig.everywhere(t, func(t *testing.T, talk mcpTalk) {
		for asked, want := range map[string]string{"2024-11-05": "2024-11-05", "2025-06-18": "2025-06-18", "1999-01-01": mcpProtocols[0]} {
			var reply struct {
				Result struct {
					ProtocolVersion string                    `json:"protocolVersion"`
					Capabilities    map[string]map[string]any `json:"capabilities"`
				} `json:"result"`
			}
			json.Unmarshal(talk("initialize", map[string]any{"protocolVersion": asked}), &reply)
			if reply.Result.ProtocolVersion != want || len(reply.Result.Capabilities) != 3 {
				t.Errorf("initialize %s = %+v", asked, reply)
			}
		}
		if raw := talk("nope", nil); !bytes.Contains(raw, []byte("-32601")) {
			t.Errorf("unknown method = %s", raw)
		}
		talk.fails(t, "nope", nil, "tool_unknown", "tools/list")
	})
	for _, tc := range []struct {
		name, body string
		headers    map[string]string
		status     int
		want       string
	}{
		{"notification", `{"jsonrpc":"2.0","method":"notifications/initialized"}`, nil, 202, ""},
		{"batch", `[{"jsonrpc":"2.0","id":"a","method":"ping"},{"jsonrpc":"2.0","method":"notifications/x"},{"jsonrpc":"2.0","id":2,"method":"ping"}]`, nil, 200, `[{"jsonrpc":"2.0","id":"a","result":{}},{"jsonrpc":"2.0","id":2,"result":{}}]`},
		{"garbage", `{"jsonrpc`, nil, 400, "-32700"},
		{"empty", ``, nil, 400, "-32700"},
		{"old protocol header", `{"jsonrpc":"2.0","id":1,"method":"ping"}`, map[string]string{"MCP-Protocol-Version": "1999-01-01"}, 400, "unsupported"},
		{"known protocol header", `{"jsonrpc":"2.0","id":1,"method":"ping"}`, map[string]string{"MCP-Protocol-Version": "2025-06-18"}, 200, "result"},
		{"another website", `{"jsonrpc":"2.0","id":1,"method":"ping"}`, map[string]string{"Origin": "https://evil.example"}, 403, "cross_site"},
	} {
		if status, raw := rig.post(t, "", tc.body, tc.headers); status != tc.status || !strings.Contains(string(raw), tc.want) {
			t.Errorf("%s = %d %s", tc.name, status, raw)
		}
	}
	for path, want := range map[string]int{"/mcp": 405, "/.well-known/oauth-protected-resource": 404, "/.well-known/oauth-authorization-server/mcp": 404} {
		resp, err := http.Get(rig.server.URL + path)
		if err != nil {
			t.Fatal(err)
		}
		if resp.Body.Close(); resp.StatusCode != want {
			t.Errorf("GET %s = %d, want %d", path, resp.StatusCode, want)
		}
	}
}

func TestMCPPrinters(t *testing.T) {
	rig := newMCPRig(t)
	rig.everywhere(t, func(t *testing.T, talk mcpTalk) {
		fleet := talk.works(t, "fleet_overview", nil)
		printers, _ := fleet.fields["printers"].([]any)
		if len(printers) != 2 || fleet.fields["ready"] != 2.0 {
			t.Fatalf("fleet = %s", fleet.Content[0].Text)
		}
		if n := len(fleet.Content[0].Text); n > 700 {
			t.Errorf("two idle printers take %d bytes", n)
		}
		for _, name := range []string{"Workshop Q2", "workshop", "profile:q1"} {
			if st := talk.works(t, "printer_status", map[string]any{"printer": name}); st.fields["id"] != "profile:q1" || fmt.Sprint(st.fields["macros"]) != "[CLEAN_NOZZLE]" {
				t.Errorf("status of %q = %s", name, st.Content[0].Text)
			}
		}
		if unknown := talk.fails(t, "printer_status", map[string]any{"printer": "nope"}, "printer_unknown", "list_printers"); len(unknown.fields["known"].([]any)) != 2 {
			t.Errorf("unknown printer = %v", unknown.fields)
		}
		talk.fails(t, "printer_status", map[string]any{"printer": "q2"}, "printer_ambiguous", "printer id")
		talk.fails(t, "printer_control", map[string]any{"printer": "workshop", "action": "pause"}, "confirm_required", "confirm=true")
		talk.fails(t, "printer_macro", map[string]any{"printer": "workshop", "name": "NOPE", "confirm": true}, "macro_unknown", "lists the macros")
		talk.fails(t, "printer_device", map[string]any{"printer": "workshop", "target": "light", "value": "dim"}, "argument_invalid", "on or off")
		talk.fails(t, "printer_device", map[string]any{"printer": "workshop", "target": "bed", "value": 55}, "confirm_required", "confirm=true")
		for _, path := range []string{"/printer-connections/profile:q1/device", "/api/printer-connections/profile%3Aq1/device", "/api/v1/printer-connections/profile:q1/%64evice?x=1"} {
			talk.fails(t, "api", map[string]any{"path": path, "method": "post", "body": map[string]any{"control": "bed", "value": 55}}, "confirm_required", "confirm=true")
		}
		if typo := talk.fails(t, "printer_status", map[string]any{"printer": "Workshp Q2"}, "printer_unknown", "list_printers"); fmt.Sprint(typo.fields["suggestions"]) != "[Workshop Q2 Office Q2]" && fmt.Sprint(typo.fields["suggestions"]) != "[Workshop Q2]" {
			t.Errorf("suggestions = %v", typo.fields)
		}
		talk.works(t, "printer_device", map[string]any{"printer": "workshop", "target": "bed", "value": 55, "confirm": true})
		talk.works(t, "printer_macro", map[string]any{"printer": "workshop", "name": "CLEAN_NOZZLE", "confirm": "true"})
		rig.printer.mu.Lock()
		scripts := strings.Join(rig.printer.scripts, "\n")
		rig.printer.scripts = nil
		rig.printer.mu.Unlock()
		if !strings.Contains(scripts, "55") || strings.Count(scripts, "CLEAN_NOZZLE") != 1 {
			t.Errorf("the printer got %q", scripts)
		}
		shot := talk.works(t, "camera_snapshot", map[string]any{"printer": "workshop", "max_px": 500})
		if len(shot.Content) != 2 || shot.Content[1].Type != "image" || shot.Content[1].MimeType != "image/jpeg" {
			t.Fatalf("camera = %d blocks", len(shot.Content))
		}
		raw, _ := base64.StdEncoding.DecodeString(shot.Content[1].Data)
		if config, err := jpeg.DecodeConfig(bytes.NewReader(raw)); err != nil || config.Width != 500 || config.Height != 250 {
			t.Errorf("camera picture is %dx%d %v", config.Width, config.Height, err)
		}
	})
	target := filepath.Join(t.TempDir(), "deep", "plate.jpg")
	saved := mcpOverStdio(t, rig.server.URL, "").works(t, "camera_snapshot", map[string]any{"printer": "office", "output_path": target})
	if info, err := os.Stat(target); err != nil || info.Size() == 0 || len(saved.Content) != 1 {
		t.Errorf("saved camera picture: %v", err)
	}
	rig.overHTTP(t, "").fails(t, "camera_snapshot", map[string]any{"printer": "office", "output_path": target}, "no_shared_files", "/api/v1/files")
}

func TestMCPVideoFrame(t *testing.T) {
	ffmpeg, err := exec.LookPath("ffmpeg")
	if err != nil {
		t.Skip("no ffmpeg")
	}
	clip, err := exec.Command(ffmpeg, "-loglevel", "error", "-f", "lavfi", "-i", "testsrc2=size=1280x720:rate=15:duration=3", "-c:v", "libx264", "-preset", "ultrafast", "-pix_fmt", "yuv420p", "-g", "15",
		"-movflags", "frag_keyframe+empty_moov+default_base_moof", "-f", "mp4", "pipe:1").Output()
	if err != nil {
		t.Skipf("no H.264 encoder: %v", err)
	}
	endless, feed := io.Pipe()
	defer endless.Close()
	go feed.Write(clip)
	ctx, cancel := context.WithTimeout(context.Background(), 20*time.Second)
	defer cancel()
	raw, err := mcpVideoFrame(ctx, endless)
	if err != nil {
		t.Fatal(err)
	}
	if small, width, height := mcpShrink(raw, 160); width != 160 || height != 90 || len(small) == 0 {
		t.Errorf("frame is %dx%d", width, height)
	}
}

func TestMCPArguments(t *testing.T) {
	rig := newMCPRig(t)
	rig.everywhere(t, func(t *testing.T, talk mcpTalk) {
		if hits := talk.works(t, "list_profiles", map[string]any{"kind": "Settings", "query": "brim", "limit": "5"}); hits.fields["total"] != 1.0 {
			t.Errorf("settings = %s", hits.Content[0].Text)
		}
		talk.works(t, "profile_search", map[string]any{"kind": "settings", "query": "wall"})
		if known := talk.fails(t, "list_profiles", map[string]any{"kind": "settings", "q": "x"}, "argument_unknown", "known arguments"); len(known.fields["known"].([]any)) == 0 {
			t.Error("an unknown argument lists the known ones")
		}
		talk.fails(t, "list_profiles", nil, "argument_missing", "kind")
		talk.fails(t, "list_profiles", map[string]any{"kind": "spoons"}, "argument_invalid", "printers")
		talk.fails(t, "get_job", map[string]any{"job_id": "nope"}, "not_found", "list_jobs")
		talk.fails(t, "slice_model", map[string]any{"printer": "x"}, "model_missing", "")
		talk.fails(t, "api", map[string]any{"path": "//evil.example/x"}, "path_invalid", "api path")
		if out := talk.works(t, "api", map[string]any{"path": "/printer-connections", "select": "connections.*.name"}); out.Content[0].Text != `["Workshop Q2","Office Q2"]` {
			t.Errorf("select = %s", out.Content[0].Text)
		}
		if out := talk.works(t, "api", map[string]any{"path": "/openapi.json", "max_bytes": 300}); len(out.Content[0].Text) > 600 || !strings.Contains(out.Content[0].Text, "Top-level keys") {
			t.Errorf("a long answer is %d bytes", len(out.Content[0].Text))
		}
	})
	strings_ := mcpArg{kind: "strings"}
	for raw, want := range map[string]string{`"a"`: `["a"]`, `["a",2]`: `["a","2"]`, `3`: `["3"]`, `"[\"x\"]"`: `["x"]`} {
		if got, ok := strings_.fit(json.RawMessage(raw)); !ok || string(got) != want {
			t.Errorf("list from %s = %s %v", raw, got, ok)
		}
	}
	for raw, ok := range map[string]bool{`1.5`: false, `"2"`: true, `"x"`: false, `true`: false, `"NaN"`: false} {
		if _, got := (mcpArg{kind: "integer"}).fit(json.RawMessage(raw)); got != ok {
			t.Errorf("integer from %s = %v", raw, got)
		}
	}
}

func (rig *mcpRig) token(t testing.TB, admin, name string, scopes ...string) string {
	t.Helper()
	talk := rig.overHTTP(t, admin)
	made := talk.works(t, "tokens", map[string]any{"action": "create", "name": name, "scopes": scopes})
	secret, _ := made.fields["token"].(string)
	if secret == "" {
		t.Fatalf("token = %s", made.Content[0].Text)
	}
	return secret
}

func TestMCPCredentialScopes(t *testing.T) {
	rig := newMCPRig(t)
	ask := map[string]any{"printer": "workshop"}
	open := rig.overHTTP(t, "").works(t, "printer_credentials", ask)
	hints, _ := open.fields["protocol_hints"].(map[string]any)
	if open.fields["api_key"] != mcpTestSecret || hints["protocol"] != "moonraker" || hints["auth_header"] != "X-Api-Key" {
		t.Errorf("credentials on this computer = %s", open.Content[0].Text)
	}
	call := map[string]any{"jsonrpc": "2.0", "id": 1, "method": "tools/call", "params": map[string]any{"name": "printer_credentials", "arguments": ask}}
	if _, raw := rig.post(t, "", call, map[string]string{"X-Forwarded-For": "203.0.113.9"}); bytes.Contains(raw, []byte(mcpTestSecret)) || !bytes.Contains(raw, []byte("credentials")) {
		t.Errorf("without tokens a proxied caller got %s", raw)
	}
	admin := rig.token(t, "", "boss", "admin")
	for _, token := range []string{"", "pk_wrong"} {
		if status, raw := rig.post(t, token, call, nil); status != 401 || bytes.Contains(raw, []byte(mcpTestSecret)) {
			t.Errorf("token %q = %d %s", token, status, raw)
		}
	}
	for _, scope := range []string{"read", "slice", "print"} {
		secret := rig.token(t, admin, scope, scope)
		for where, talk := range map[string]mcpTalk{"http": rig.overHTTP(t, secret), "stdio": mcpOverStdio(t, rig.server.URL, secret), "older server": mcpOverStdio(t, rig.old.URL, secret)} {
			out := talk.tool(t, "printer_credentials", ask)
			if !out.IsError || strings.Contains(out.Content[0].Text, mcpTestSecret) {
				t.Errorf("%s token over %s got %s", scope, where, out.Content[0].Text)
			}
			talk.works(t, "fleet_overview", nil)
			control := talk.tool(t, "printer_device", map[string]any{"printer": "workshop", "target": "bed", "value": 0, "confirm": true})
			if control.IsError != (scope != "print") {
				t.Errorf("%s token over %s setting the bed: %s", scope, where, control.Content[0].Text)
			}
			talk.fails(t, "tokens", nil, "forbidden", "tokens action=create")
		}
	}
	for where, talk := range map[string]mcpTalk{"http": rig.overHTTP(t, admin), "stdio": mcpOverStdio(t, rig.server.URL, admin)} {
		if out := talk.works(t, "printer_credentials", ask); out.fields["api_key"] != mcpTestSecret {
			t.Errorf("admin over %s got %s", where, out.Content[0].Text)
		}
	}
	if raw := string(mcpToolList(true)); !strings.Contains(raw, "printer_credentials") {
		t.Error("printer_credentials isn't listed")
	}
	mcpOverStdio(t, rig.server.URL, "pk_wrong").fails(t, "fleet_overview", nil, "access_token_required", "PANCAKE_TOKEN")
}

func TestMCPWorkspace(t *testing.T) {
	rig := newMCPRig(t)
	talk := rig.overHTTP(t, "")
	api := func(method, path, session string, body any) int {
		raw, _ := json.Marshal(body)
		req, _ := http.NewRequest(method, rig.server.URL+path, bytes.NewReader(raw))
		req.Header.Set("Content-Type", "application/json")
		req.Header.Set(sessionHeader, session)
		resp, err := http.DefaultClient.Do(req)
		if err != nil {
			t.Fatal(err)
		}
		resp.Body.Close()
		return resp.StatusCode
	}
	talk.fails(t, "workspace", nil, "workspace_empty", "projects")
	doc := map[string]any{"objects": []any{}, "projectPlates": []any{}, "plateIndex": 1, "project": nil, "printer": "profile:q1", "process": "", "dirty": map[string]any{"process": map[string]any{"brim_width": 3}}, "files": map[string]any{}, "own_field": "kept"}
	if status := api("PUT", "/api/projects/bracket", "browser-tab", map[string]any{"operationId": "one", "expectedRevision": 0, "record": map[string]any{"doc": doc, "meta": map[string]any{"name": "Bracket", "objects": 0, "savedAt": 1}}}); status != 200 {
		t.Fatalf("project = %d", status)
	}
	api("POST", "/api/project-leases/bracket", "browser-tab", map[string]any{"session": "browser-tab", "label": "Firefox", "take": true})
	talk.works(t, "workspace", map[string]any{"action": "open", "project": "bracket"})
	if status := api("PATCH", "/api/workspace", "browser-tab", map[string]any{"project": "bracket", "tab": "device"}); status != 204 {
		t.Fatalf("workspace view = %d", status)
	}
	talk.fails(t, "workspace", nil, "workspace_empty", "projects")
	model := base64.StdEncoding.EncodeToString([]byte("solid x\nendsolid x\n"))
	add := []any{map[string]any{"op": "add", "content_base64": model, "filename": "part.stl", "x": 50, "y": 60}}
	talk.fails(t, "workspace", map[string]any{"project": "bracket", "action": "edit", "edits": add}, "lease_held", "take_over=true")
	talk.works(t, "workspace", map[string]any{"project": "bracket", "action": "edit", "edits": add, "take_over": true})
	talk.works(t, "workspace", map[string]any{"project": "bracket", "action": "edit", "edits": []any{map[string]any{"op": "update", "object": "part", "x": 70, "rot_z": 90, "scale": 2, "copies": 2, "settings": map[string]any{"wall_loops": 4}},
		map[string]any{"op": "settings", "process": map[string]any{"brim_width": nil, "wall_loops": 3}}}})
	bad := talk.fails(t, "workspace", map[string]any{"project": "bracket", "action": "edit", "edits": []any{map[string]any{"op": "remove", "object": 1}, map[string]any{"op": "remove", "object": 1}}}, "object_unknown", "object id")
	if !strings.HasPrefix(bad.fields["error"].(string), "edit 2") {
		t.Errorf("a bad edit = %v", bad.fields)
	}
	local := filepath.Join(t.TempDir(), "local.stl")
	if err := os.WriteFile(local, []byte("solid y\nendsolid y\n"), 0o600); err != nil {
		t.Fatal(err)
	}
	fromDisk := []any{map[string]any{"op": "add", "file_path": local, "x": 10, "y": 10}}
	talk.fails(t, "workspace", map[string]any{"project": "bracket", "action": "edit", "edits": fromDisk}, "no_shared_files", "/api/v1/files")
	near := mcpOverStdio(t, rig.server.URL, "")
	near.works(t, "workspace", map[string]any{"project": "bracket", "action": "edit", "edits": fromDisk})
	near.works(t, "workspace", map[string]any{"project": "bracket", "action": "edit", "edits": []any{map[string]any{"op": "remove", "object": "local.stl"}}})
	near.fails(t, "slice_model", map[string]any{"printer": "x"}, "model_missing", "file_path")
	view := talk.works(t, "workspace", map[string]any{"project": "bracket"})
	if text := view.Content[0].Text; !strings.Contains(text, `{"x":70,"y":60,"rot_z":90}`) || !strings.Contains(text, `"scale":[2,2,2]`) || !strings.Contains(text, `"process":{"wall_loops":3}`) {
		t.Errorf("workspace = %s", text)
	}
	whole := talk.works(t, "projects", map[string]any{"action": "get", "project": "Bracket", "verbose": true})
	if !strings.Contains(whole.Content[0].Text, `"own_field":"kept"`) {
		t.Error("an edit dropped a field it doesn't know")
	}
	plate, err := mcpReadPlate(json.RawMessage(whole.Content[0].Text))
	if err != nil {
		t.Fatal(err)
	}
	spec, err := plate.spec()
	if err != nil || len(spec.Files) != 1 || spec.Printer.Name != "profile:q1" || string(spec.Settings["wall_loops"]) != "3" {
		t.Fatalf("spec = %+v %v", spec, err)
	}
	plate.objects[0]["volumes"] = json.RawMessage(`[{"id":9}]`)
	if _, err := plate.spec(); err == nil || mcpProblemOf(err).Code != "app_only" {
		t.Errorf("parts can't be sliced here, got %v", err)
	}
}

func TestMCPResourcesAndPrompts(t *testing.T) {
	rig := newMCPRig(t)
	rig.everywhere(t, func(t *testing.T, talk mcpTalk) {
		if raw := string(talk("resources/list", nil)); !strings.Contains(raw, "pancake://fleet") || !strings.Contains(raw, "Workshop Q2 status") {
			t.Errorf("resources = %s", raw)
		}
		if raw := string(talk("resources/templates/list", nil)); !strings.Contains(raw, "pancake://jobs/{id}/summary") {
			t.Errorf("templates = %s", raw)
		}
		for uri, want := range map[string]string{"pancake://fleet": `\"ready\":2`, "pancake://llms": "OpenAPI", "pancake://openapi": "openapi", "pancake://printers/profile%3Aq2/status": "Office Q2", "pancake://printers/nope/status": "printer_unknown", "pancake://nope": "-32002"} {
			if raw := string(talk("resources/read", map[string]any{"uri": uri})); !strings.Contains(raw, want) {
				t.Errorf("%s = %.300s", uri, raw)
			}
		}
		if raw := string(talk("prompts/list", nil)); strings.Count(raw, `"arguments"`) != len(mcpPrompts) {
			t.Errorf("prompts = %s", raw)
		}
		if raw := string(talk("prompts/get", map[string]any{"name": "slice-and-print", "arguments": map[string]string{"model": "a.stl", "printer": "Q2"}})); !strings.Contains(raw, "Slice a.stl and print it on Q2.") {
			t.Errorf("prompt = %s", raw)
		}
		if raw := string(talk("prompts/get", map[string]any{"name": "slice-and-print"})); !strings.Contains(raw, "needs model") {
			t.Errorf("a prompt without its argument = %s", raw)
		}
	})
	for _, p := range mcpPrompts {
		args := map[string]string{}
		for _, a := range p.Args {
			if a.Required {
				args[a.Name] = "X"
			}
		}
		for range 2 {
			out, err := mcpPrompt(p.Name, args)
			if err != nil {
				t.Fatal(err)
			}
			text := out.(map[string]any)["messages"].([]any)[0].(map[string]any)["content"].(mcpContent).Text
			if strings.ContainsAny(text, "{}|") || strings.Contains(text, " \n") {
				t.Errorf("%s has unfilled blanks: %s", p.Name, text)
			}
			for _, a := range p.Args {
				args[a.Name] = "X"
			}
		}
	}
}

func TestMCPStdioKeepsAnswering(t *testing.T) {
	stuck, release := make(chan struct{}), make(chan struct{})
	var once sync.Once
	slow := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		once.Do(func() { close(stuck) })
		select {
		case <-r.Context().Done():
		case <-release:
		}
	}))
	defer slow.Close()
	defer close(release)
	input, toServer := io.Pipe()
	fromServer, output := io.Pipe()
	m := &mcpServer{endpoint: func() mcpEndpoint { return mcpEndpoint{url: slow.URL} }}
	done := make(chan error, 1)
	go func() { done <- m.serve(input, output) }()
	reader := bufio.NewReader(fromServer)
	send := func(line string) { io.WriteString(toServer, line+"\n") }
	send(`{"jsonrpc":"2.0","id":"slow","method":"tools/call","params":{"name":"fleet_overview"}}`)
	<-stuck
	send(`{"jsonrpc":"2.0","id":7,"method":"ping"}`)
	if line, _ := reader.ReadString('\n'); !strings.Contains(line, `"id":7`) {
		t.Fatalf("ping during a slow call = %s", line)
	}
	send(`{"jsonrpc":"2.0","method":"notifications/cancelled","params":{"requestId":"slow"}}`)
	send(`{"jsonrpc":"2.0","id":8,"method":"ping"}`)
	if line, _ := reader.ReadString('\n'); !strings.Contains(line, `"id":8`) {
		t.Fatalf("after cancelling = %s", line)
	}
	toServer.Close()
	select {
	case err := <-done:
		if err != nil {
			t.Error(err)
		}
	case <-time.After(5 * time.Second):
		t.Fatal("the server didn't stop with its input")
	}
}

func BenchmarkMCP(b *testing.B) {
	rig := newMCPRig(b)
	rig.overHTTP(b, "").works(b, "fleet_overview", nil)
	for _, where := range []struct {
		name string
		talk mcpTalk
	}{{"http", rig.overHTTP(b, "")}, {"stdio", mcpOverStdio(b, rig.server.URL, "")}} {
		for _, call := range []struct {
			tool string
			args map[string]any
		}{{"tools/list", nil}, {"fleet_overview", nil}, {"printer_status", map[string]any{"printer": "Workshop Q2"}}, {"list_printers", nil}, {"list_jobs", nil}, {"list_profiles", map[string]any{"kind": "settings", "query": "brim"}}, {"print_queue", nil}, {"api", map[string]any{"path": "/print-queue"}}} {
			b.Run(where.name+"/"+strings.ReplaceAll(call.tool, "/", "_"), func(b *testing.B) {
				took := make([]time.Duration, 0, b.N)
				size := 0
				for range b.N {
					start := time.Now()
					if call.tool == "tools/list" {
						size = len(where.talk(call.tool, nil))
					} else {
						size = len(where.talk.works(b, call.tool, call.args).Content[0].Text)
					}
					took = append(took, time.Since(start))
				}
				sort.Slice(took, func(i, j int) bool { return took[i] < took[j] })
				at := func(share float64) float64 {
					return float64(took[min(int(share*float64(len(took))), len(took)-1)].Microseconds())
				}
				b.ReportMetric(at(0.5), "p50-us")
				b.ReportMetric(at(0.95), "p95-us")
				b.ReportMetric(float64(size), "bytes")
			})
		}
	}
	if !slices.Contains(mcpToolNames(), "fleet_overview") {
		b.Fatal("no fleet_overview")
	}
}
