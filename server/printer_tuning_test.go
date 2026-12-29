package main

import (
	"bufio"
	"context"
	"crypto/sha1"
	"encoding/base64"
	"encoding/json"
	"fmt"
	"io"
	"net"
	"net/http"
	"net/http/httptest"
	"net/netip"
	"net/url"
	"strings"
	"sync"
	"sync/atomic"
	"testing"
	"time"
)

func tuningRequest(control, fan string, value int) bambuControlRequest {
	return bambuControlRequest{Control: control, Fan: fan, Value: &value}
}

func lanAddress(t *testing.T) (string, *hostPolicy) {
	t.Helper()
	addrs, _ := net.InterfaceAddrs()
	for _, addr := range addrs {
		if n, ok := addr.(*net.IPNet); ok && n.IP.To4() != nil && n.IP.IsPrivate() {
			return n.IP.String(), &hostPolicy{prefixes: []netip.Prefix{netip.MustParsePrefix(n.IP.String() + "/32")}}
		}
	}
	t.Skip("no private IPv4 address to listen on")
	return "", nil
}

func listenAt(t *testing.T, address string) net.Listener {
	t.Helper()
	l, err := net.Listen("tcp", address)
	if err != nil {
		t.Skipf("%s is taken: %v", address, err)
	}
	return l
}

func TestMoonrakerTuningAndMacros(t *testing.T) {
	host, policy := lanAddress(t)
	fake := qidiQ2Moonraker()
	fake.objects = append(fake.objects, "gcode_move", "gcode_macro CLEAN_NOZZLE", "gcode_macro _HIDDEN", "gcode_macro PAUSE", "gcode_macro T0", "gcode_macro SLOW")
	fake.status["print_stats"] = map[string]any{"state": "printing", "filename": ""}
	fake.status["gcode_move"] = map[string]any{"speed_factor": 1.1, "extrude_factor": 0.95, "homing_origin": []float64{0, 0, -0.05, 0}}
	var restarts atomic.Int32
	release := make(chan struct{})
	server := httptest.NewUnstartedServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		if r.URL.Path == "/printer/firmware_restart" {
			restarts.Add(1)
			io.WriteString(w, `{"result":"ok"}`)
			return
		}
		if r.URL.Path == "/printer/gcode/script" {
			raw, _ := io.ReadAll(r.Body)
			if strings.Contains(string(raw), "SLOW") {
				<-release
				return
			}
			r.Body = io.NopCloser(strings.NewReader(string(raw)))
		}
		fake.ServeHTTP(w, r)
	}))
	server.Listener.Close()
	server.Listener = listenAt(t, net.JoinHostPort(host, "0"))
	server.Start()
	defer server.Close()
	defer close(release)
	sends := NewSendManager(nil)
	sends.conns = []*PrinterConfig{{Printer: "p1", Name: "Test", Kind: "moonraker", URL: server.URL, hosts: policy, CredentialFile: t.TempDir() + "/none"}}
	s := &Server{sends: sends}
	mux := http.NewServeMux()
	mux.HandleFunc("POST /{printer}/device", s.deviceControl)
	mux.HandleFunc("POST /{printer}/macro", s.runMacro)
	mux.HandleFunc("POST /{printer}/control", s.controlConnection)
	defer sends.hub.subscribe()()
	st, _ := sends.hub.watched(context.Background(), "p1", 5*time.Second, func(st PrinterStatus) bool { return st.Online })
	if st.SpeedPercent == nil || *st.SpeedPercent != 110 || *st.FlowPercent != 95 || *st.ZOffset != -50 {
		t.Fatalf("tuning = %+v", st)
	}
	if fmt.Sprint(st.Macros) != "[CLEAN_NOZZLE SLOW]" {
		t.Fatalf("macros = %v", st.Macros)
	}
	saved := macroWait
	macroWait = 300 * time.Millisecond
	defer func() { macroWait = saved }()
	for _, tc := range []struct {
		path, body string
		code       int
		script     string
	}{
		{"device", `{"control":"speed_percent","value":120}`, 204, "M220 S120"},
		{"device", `{"control":"flow_percent","value":98}`, 204, "M221 S98"},
		{"device", `{"control":"z_offset","value":-40}`, 204, "SET_GCODE_OFFSET Z=-0.040 MOVE=1"},
		{"device", `{"control":"z_offset","value":-500}`, 422, ""},
		{"device", `{"control":"speed_percent","value":5000}`, 422, ""},
		{"macro", `{"name":"CLEAN_NOZZLE"}`, 200, "CLEAN_NOZZLE"},
		{"macro", `{"name":"_HIDDEN"}`, 422, ""},
		{"macro", `{"name":"CLEAN_NOZZLE\nM112"}`, 422, ""},
		{"macro", `{"name":"SLOW"}`, 200, ""},
		{"control", `{"action":"restart_firmware"}`, 204, ""},
	} {
		fake.mu.Lock()
		fake.scripts = nil
		fake.mu.Unlock()
		w := httptest.NewRecorder()
		mux.ServeHTTP(w, httptest.NewRequest("POST", "/p1/"+tc.path, strings.NewReader(tc.body)))
		fake.mu.Lock()
		sent := strings.Join(fake.scripts, "|")
		fake.mu.Unlock()
		if w.Code != tc.code || sent != tc.script {
			t.Errorf("%s %s: %d %s, sent %q", tc.path, tc.body, w.Code, w.Body, sent)
		}
		if strings.Contains(tc.body, "SLOW") && !strings.Contains(w.Body.String(), `"running":true`) {
			t.Errorf("slow macro: %s", w.Body)
		}
	}
	if n := restarts.Load(); n != 1 {
		t.Errorf("restarts = %d", n)
	}
	fake.mu.Lock()
	fake.status["print_stats"] = map[string]any{"state": "standby"}
	fake.mu.Unlock()
	h, base, _ := moonrakerSession(t, fake)
	if st, err := statusMoonraker(context.Background(), h, base); err != nil || st.Controls.ZOffset != nil || st.ZOffset == nil {
		t.Errorf("idle z offset: %v %+v", err, st.Controls)
	}
}

func fakeSocketPrinter(t *testing.T, address string, answer func(map[string]any) string) (func() map[string]any, func()) {
	t.Helper()
	listener := listenAt(t, address)
	var mu sync.Mutex
	var got map[string]any
	go func() {
		for {
			conn, err := listener.Accept()
			if err != nil {
				return
			}
			go func() {
				defer conn.Close()
				br := bufio.NewReader(conn)
				req, err := http.ReadRequest(br)
				if err != nil {
					return
				}
				sum := sha1.Sum([]byte(req.Header.Get("Sec-WebSocket-Key") + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11"))
				fmt.Fprintf(conn, "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: %s\r\n\r\n", base64.StdEncoding.EncodeToString(sum[:]))
				ws := &sdcpConn{conn: conn, br: br}
				for {
					raw, err := ws.readMessage()
					if err != nil {
						return
					}
					var message map[string]any
					json.Unmarshal(raw, &message)
					mu.Lock()
					got = message
					mu.Unlock()
					ws.writeFrame(1, []byte(answer(message)))
				}
			}()
		}
	}()
	return func() map[string]any { mu.Lock(); defer mu.Unlock(); return got }, func() { listener.Close() }
}

func TestCrealityTuning(t *testing.T) {
	host, policy := lanAddress(t)
	last, stop := fakeSocketPrinter(t, net.JoinHostPort(host, "9999"), func(map[string]any) string { return `{"state":1}` })
	defer stop()
	p := &PrinterConfig{Printer: "p1", Name: "K1", Kind: "creality", Host: host, hosts: policy}
	var state crealityState
	var pkt crealityPacket
	if err := decodeLoose([]byte(`{"state":1,"curFeedratePct":100,"curFlowratePct":"97","modelFanPct":40,"caseFanPct":0,"auxiliaryFanPct":100}`), &pkt); err != nil || !state.apply(pkt) {
		t.Fatal(err)
	}
	st := state.status()
	if *st.SpeedPercent != 100 || *st.FlowPercent != 97 || fmt.Sprint(st.Fans) != "map[auxiliary:100 chamber:0 part:40]" {
		t.Fatalf("status = %+v", st)
	}
	for _, tc := range []struct {
		in   bambuControlRequest
		want string
	}{
		{tuningRequest("speed_percent", "", 120), `{"setFeedratePct":120}`},
		{tuningRequest("flow_percent", "", 98), `{"setFlowratePct":98}`},
		{tuningRequest("fan", "chamber", 100), `{"gcodeCmd":"M106 P1 S255"}`},
		{tuningRequest("fan", "auxiliary", 50), `{"gcodeCmd":"M106 P2 S128"}`},
	} {
		if _, _, err := bambuDeviceCommand(st, tc.in); err != nil {
			t.Errorf("%s refused: %v", tc.want, err)
		}
		if _, err := (crealityDriver{}).controlDevice(context.Background(), nil, p, "", tc.in, st); err != nil {
			t.Fatalf("%s: %v", tc.want, err)
		}
		if raw, _ := json.Marshal(last()["params"]); string(raw) != tc.want {
			t.Errorf("sent %s, want %s", raw, tc.want)
		}
	}
	for _, in := range []bambuControlRequest{tuningRequest("speed_percent", "", 900), tuningRequest("z_offset", "", 0), tuningRequest("fan", "nope", 5)} {
		if _, err := (crealityDriver{}).controlDevice(context.Background(), nil, p, "", in, st); err == nil {
			t.Errorf("%+v was accepted", in)
		}
	}
}

func TestCentauriTuning(t *testing.T) {
	host, policy := lanAddress(t)
	last, stop := fakeSocketPrinter(t, net.JoinHostPort(host, "3030"), func(m map[string]any) string {
		return fmt.Sprintf(`{"Data":{"Cmd":%v,"Data":{"Ack":0}}}`, m["Data"].(map[string]any)["Cmd"])
	})
	defer stop()
	p := &PrinterConfig{Printer: "p1", Name: "CC", Kind: "elegoolink", URL: "http://" + host, hosts: policy, model: "Elegoo Centauri Carbon"}
	var s sdcpStatus
	if err := decodeLoose([]byte(`{"CurrentStatus":[1],"CurrentFanSpeed":{"ModelFan":80,"AuxiliaryFan":50,"BoxFan":0},"PrintInfo":{"Status":13,"PrintSpeedPct":100,"TotalLayer":10,"CurrentLayer":2,"Filename":"/local/a.gcode"}}`), &s); err != nil {
		t.Fatal(err)
	}
	st := elegooStatus(&s)
	if *st.SpeedPercent != 100 || fmt.Sprint(st.Fans) != "map[auxiliary:50 chamber:0 part:80]" {
		t.Fatalf("status = %+v", st)
	}
	for _, tc := range []struct {
		in   bambuControlRequest
		want string
	}{
		{tuningRequest("speed_percent", "", 130), `{"PrintSpeedPct":130}`},
		{tuningRequest("fan", "chamber", 60), `{"TargetFanSpeed":{"BoxFan":60}}`},
	} {
		if _, _, err := bambuDeviceCommand(st, tc.in); err != nil {
			t.Errorf("%s refused: %v", tc.want, err)
		}
		if _, err := (elegooDriver{}).controlDevice(context.Background(), nil, p, "", tc.in, st); err != nil {
			t.Fatalf("%s: %v", tc.want, err)
		}
		data := last()["Data"].(map[string]any)
		if raw, _ := json.Marshal(data["Data"]); string(raw) != tc.want || data["Cmd"] != 403.0 {
			t.Errorf("sent %v %s, want 403 %s", data["Cmd"], raw, tc.want)
		}
	}
	if _, err := (elegooDriver{}).controlDevice(context.Background(), nil, p, "", tuningRequest("speed_percent", "", 120), st); err == nil {
		t.Error("a speed between the presets was accepted")
	}
}

func TestPrusaLinkReportsSpeedAndFlow(t *testing.T) {
	server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		io.WriteString(w, `{"printer":{"state":"PRINTING","speed":110,"flow":95}}`)
	}))
	defer server.Close()
	base, _ := url.Parse(server.URL)
	st, err := statusPrusalink(context.Background(), &hostSession{client: server.Client(), printer: &PrinterConfig{Kind: "prusalink"}}, base)
	if err != nil || *st.SpeedPercent != 110 || *st.FlowPercent != 95 || st.Controls != nil {
		t.Fatalf("%v %+v", err, st)
	}
}
