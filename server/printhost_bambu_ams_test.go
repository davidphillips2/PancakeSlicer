package main

import (
	"bufio"
	"context"
	"crypto/sha256"
	"crypto/tls"
	"encoding/json"
	"fmt"
	"maps"
	"net"
	"net/http"
	"net/http/httptest"
	"net/netip"
	"os"
	"path/filepath"
	"strings"
	"sync"
	"testing"
	"time"
)

type fakeBambu struct {
	mu       sync.Mutex
	report   map[string]any
	sessions map[net.Conn]bool
	sent     []map[string]any
	refuse   string
	apply    func(scope string, command, report map[string]any)
}

func (f *fakeBambu) publish(conn net.Conn, message any) {
	raw, _ := json.Marshal(message)
	mqttWrite(conn, 0x30, append(mqttString("device/TEST/report"), raw...))
}

func (f *fakeBambu) push() {
	print := maps.Clone(f.report)
	print["command"], print["msg"] = "push_status", 0
	for conn := range f.sessions {
		f.publish(conn, map[string]any{"print": print})
	}
}

func (f *fakeBambu) serve(conn net.Conn) {
	defer conn.Close()
	r := bufio.NewReader(conn)
	for {
		kind, body, err := mqttRead(r)
		if err != nil {
			break
		}
		f.mu.Lock()
		switch kind {
		case 1:
			mqttWrite(conn, 0x20, []byte{0, 0})
		case 8:
			mqttWrite(conn, 0x90, []byte{0, 1, 0})
			f.sessions[conn] = true
		case 3:
			var message map[string]map[string]any
			json.Unmarshal(mqttPayload(kind, body), &message)
			for scope, command := range message {
				if command["command"] == "pushall" {
					f.push()
					continue
				}
				f.sent = append(f.sent, map[string]any{scope: command})
				echo := maps.Clone(command)
				echo["result"], echo["reason"] = "success", ""
				if f.refuse != "" {
					echo["result"], echo["reason"], echo["err_code"] = "fail", f.refuse, 7
				}
				for open := range f.sessions {
					f.publish(open, map[string]any{scope: echo})
				}
				if f.refuse == "" && f.apply != nil {
					f.apply(scope, command, f.report)
					f.push()
				}
			}
		}
		f.mu.Unlock()
	}
	f.mu.Lock()
	delete(f.sessions, conn)
	f.mu.Unlock()
}

func (f *fakeBambu) last(t *testing.T, scope string) map[string]any {
	t.Helper()
	f.mu.Lock()
	defer f.mu.Unlock()
	if len(f.sent) == 0 || f.sent[len(f.sent)-1][scope] == nil {
		t.Fatalf("no %s command reached the printer: %v", scope, f.sent)
	}
	command := maps.Clone(f.sent[len(f.sent)-1][scope].(map[string]any))
	delete(command, "sequence_id")
	return command
}

func (f *fakeBambu) count() int {
	f.mu.Lock()
	defer f.mu.Unlock()
	return len(f.sent)
}

func privateAddress(t *testing.T) string {
	t.Helper()
	addrs, _ := net.InterfaceAddrs()
	for _, addr := range addrs {
		if n, ok := addr.(*net.IPNet); ok && n.IP.To4() != nil && n.IP.IsPrivate() {
			return n.IP.String()
		}
	}
	t.Skip("no private IPv4 address to listen on")
	return ""
}

func startFakeBambu(t *testing.T, report string, apply func(string, map[string]any, map[string]any)) (*fakeBambu, func(path, body string) (int, string), func(func(PrinterStatus) bool) PrinterStatus) {
	t.Helper()
	cert := issueCameraTestCert(t, "TEST", false, nil)
	host := privateAddress(t)
	listener, err := tls.Listen("tcp", net.JoinHostPort(host, "8883"), &tls.Config{Certificates: []tls.Certificate{cert}})
	if err != nil {
		t.Skipf("port 8883 is taken: %v", err)
	}
	t.Cleanup(func() { listener.Close() })
	f := &fakeBambu{sessions: map[net.Conn]bool{}, apply: apply}
	if err := json.Unmarshal([]byte(report), &f.report); err != nil {
		t.Fatal(err)
	}
	go func() {
		for {
			conn, err := listener.Accept()
			if err != nil {
				return
			}
			go f.serve(conn)
		}
	}()
	credential := filepath.Join(t.TempDir(), "code")
	if err := os.WriteFile(credential, []byte("12345678"), 0o600); err != nil {
		t.Fatal(err)
	}
	pin := sha256.Sum256(cert.Certificate[0])
	p := &PrinterConfig{Printer: "p1", Name: "Test printer", Kind: "bambu-lan", Host: host, hosts: &hostPolicy{prefixes: []netip.Prefix{netip.MustParsePrefix(host + "/32")}}, Serial: "TEST", TLS: "pin", fingerprint: pin[:], CredentialFile: credential}
	sends := NewSendManager(nil)
	sends.conns = []*PrinterConfig{p}
	s := &Server{sends: sends}
	mux := http.NewServeMux()
	mux.HandleFunc("POST /api/printer-connections/{printer}/device", s.deviceControl)
	mux.HandleFunc("POST /api/printer-connections/{printer}/control", s.controlConnection)
	mux.HandleFunc("POST /api/printer-connections/{printer}/load", s.loadFilament)
	mux.HandleFunc("POST /api/printer-connections/{printer}/tag", s.readTrayTag)
	mux.HandleFunc("POST /api/printer-connections/{printer}/dry", s.dryFilament)
	mux.HandleFunc("POST /api/printer-connections/{printer}/gcode", s.printerGcode)
	t.Cleanup(sends.hub.subscribe())
	wait := func(ready func(PrinterStatus) bool) PrinterStatus {
		t.Helper()
		st, _ := sends.hub.watched(context.Background(), "p1", 5*time.Second, ready)
		if !ready(st) {
			t.Fatalf("status never matched: %+v", st)
		}
		return st
	}
	wait(func(st PrinterStatus) bool { return st.Online })
	post := func(path, body string) (int, string) {
		t.Helper()
		sends.mu.Lock()
		clear(sends.buckets)
		sends.mu.Unlock()
		w := httptest.NewRecorder()
		mux.ServeHTTP(w, httptest.NewRequest("POST", "/api/printer-connections/p1/"+path, strings.NewReader(body)))
		return w.Code, w.Body.String()
	}
	return f, post, wait
}

func wantCommand(t *testing.T, got map[string]any, want string) {
	t.Helper()
	var fields map[string]any
	if err := json.Unmarshal([]byte(want), &fields); err != nil {
		t.Fatal(err)
	}
	a, _ := json.Marshal(got)
	b, _ := json.Marshal(fields)
	if string(a) != string(b) {
		t.Errorf("command = %s, want %s", a, b)
	}
}

const classicReport = `{"gcode_state":"IDLE","home_flag":%d,"ams":{"insert_flag":true,"power_on_flag":false,"tray_now":"255","ams":[
 {"id":"0","humidity":"4","humidity_raw":"38","temp":"25.6","info":"1","tray":[
  {"id":"0","tray_type":"PLA","tray_color":"FFFFFFFF","nozzle_temp_min":"190","nozzle_temp_max":"240"},
  {"id":"1","tray_type":"PETG","tray_color":"FF0000FF","nozzle_temp_min":"220","nozzle_temp_max":"270"},{"id":"2"},{"id":"3"}]}]},
 "vt_tray":{"id":"254","tray_type":"ABS","tray_color":"000000FF","nozzle_temp_min":"240","nozzle_temp_max":"280"}}`

func applyAMS(scope string, command, report map[string]any) {
	ams := report["ams"].(map[string]any)
	flag := func(bit int, on any) {
		flags := int64(report["home_flag"].(float64)) &^ (1 << bit)
		if on == true {
			flags |= 1 << bit
		}
		report["home_flag"] = float64(flags)
	}
	switch command["command"] {
	case "print_option":
		flag(10, command["auto_switch_filament"])
	case "ams_user_setting":
		ams["insert_flag"], ams["power_on_flag"] = command["tray_read_option"], command["startup_read_option"]
		flag(7, command["calibrate_remain_flag"])
	}
}

func TestBambuAMSSettingsRoundTrip(t *testing.T) {
	f, post, wait := startFakeBambu(t, fmt.Sprintf(classicReport, 1<<7), applyAMS)
	st := wait(func(st PrinterStatus) bool { return st.AMSSettings != nil })
	if s := st.AMSSettings; *s.AutoRefill || !*s.ReadInsert || *s.ReadStartup || !*s.Remaining {
		t.Fatalf("settings = %+v", s)
	}
	if u := st.AMS[0]; u.Kind != "ams" || *u.Humidity != 38 || *u.Temp != 25.6 || u.Dryer != nil {
		t.Fatalf("unit = %+v", u)
	}
	for _, tc := range []struct{ body, want string }{
		{`{"control":"ams_auto_refill","value":1}`, `{"command":"print_option","auto_switch_filament":true}`},
		{`{"control":"ams_read_insert","value":0}`, `{"command":"ams_user_setting","ams_id":-1,"startup_read_option":false,"tray_read_option":false,"calibrate_remain_flag":true}`},
		{`{"control":"ams_read_startup","value":1}`, `{"command":"ams_user_setting","ams_id":-1,"startup_read_option":true,"tray_read_option":false,"calibrate_remain_flag":true}`},
		{`{"control":"ams_remaining","value":0}`, `{"command":"ams_user_setting","ams_id":-1,"startup_read_option":true,"tray_read_option":false,"calibrate_remain_flag":false}`},
	} {
		if code, body := post("device", tc.body); code != 200 || !strings.Contains(body, "confirmed") {
			t.Fatalf("%s: %d %s", tc.body, code, body)
		}
		wantCommand(t, f.last(t, "print"), tc.want)
	}
	if code, body := post("device", `{"control":"ams_remaining","value":2}`); code != 422 {
		t.Errorf("out of range value: %d %s", code, body)
	}
	f.mu.Lock()
	f.refuse = "ams busy"
	f.mu.Unlock()
	if code, body := post("device", `{"control":"ams_auto_refill","value":0}`); code != 502 || !strings.Contains(body, "ams busy") {
		t.Errorf("refusal: %d %s", code, body)
	}
}

func TestBambuLoadAndReadTag(t *testing.T) {
	f, post, wait := startFakeBambu(t, fmt.Sprintf(classicReport, 0), func(_ string, command, report map[string]any) {
		if command["command"] == "ams_change_filament" {
			report["ams"].(map[string]any)["tray_now"] = fmt.Sprint(command["target"])
		}
	})
	if code, body := post("tag", `{"slot":"ams0.1"}`); code != 200 {
		t.Fatalf("tag: %d %s", code, body)
	}
	wantCommand(t, f.last(t, "print"), `{"command":"gcode_line","param":"M620 R1 \n"}`)
	if code, body := post("load", `{"slot":"ams0.1"}`); code != 200 {
		t.Fatalf("load: %d %s", code, body)
	}
	wantCommand(t, f.last(t, "print"), `{"command":"ams_change_filament","target":1,"ams_id":0,"slot_id":1,"curr_temp":245,"tar_temp":245}`)
	wait(func(st PrinterStatus) bool { return len(st.Trays) > 1 && st.Trays[1].Active })
	if code, body := post("load", `{"slot":"ext"}`); code != 200 {
		t.Fatalf("load external: %d %s", code, body)
	}
	wantCommand(t, f.last(t, "print"), `{"command":"ams_change_filament","target":254,"ams_id":254,"slot_id":0,"curr_temp":245,"tar_temp":260}`)
	wait(func(st PrinterStatus) bool { return st.Trays[len(st.Trays)-1].Active })
	sent := f.count()
	for _, tc := range []struct {
		path, body string
		code       int
	}{{"tag", `{"slot":"ams0.0"}`, 409}, {"tag", `{"slot":"ext"}`, 409}, {"load", `{"slot":"ams0.2"}`, 422}, {"load", `{"slot":"ams9.0"}`, 409}, {"dry", `{"unit":0,"temp":45,"hours":8}`, 422}} {
		if code, body := post(tc.path, tc.body); code != tc.code {
			t.Errorf("%s %s: %d %s, want %d", tc.path, tc.body, code, body, tc.code)
		}
	}
	f.mu.Lock()
	f.report["gcode_state"] = "RUNNING"
	f.push()
	f.mu.Unlock()
	wait(func(st PrinterStatus) bool { return st.State == "printing" })
	if code, body := post("load", `{"slot":"ams0.0"}`); code != 409 {
		t.Errorf("load while printing: %d %s", code, body)
	}
	if f.count() != sent {
		t.Error("a refused request still reached the printer")
	}
}

func TestBambuDryingNewProtocol(t *testing.T) {
	report := `{"gcode_state":"IDLE","cfg":"40001","fun":"0","aux":"0","stat":"0","fun2":"20","home_flag":0,"ams":{"tray_now":"255","ams":[
  {"id":"0","humidity_raw":"41","temp":"24","info":"3","tray":[{"id":"0","tray_type":"PETG"},{"id":"1","tray_type":"PLA-CF"}]},
  {"id":"128","humidity_raw":"20","temp":"24","info":"4","tray":[{"id":"0","tray_type":"PA-CF","nozzle_temp_min":"260","nozzle_temp_max":"300"}]}]}}`
	f, post, wait := startFakeBambu(t, report, func(_ string, command, report map[string]any) {
		if command["command"] == "ams_filament_drying" {
			unit := report["ams"].(map[string]any)["ams"].([]any)[1].(map[string]any)
			unit["dry_time"] = command["duration"].(float64) * 60
		}
	})
	st := wait(func(st PrinterStatus) bool { return len(st.AMS) == 2 })
	if s := st.AMSSettings; !*s.AutoRefill || !*s.ReadInsert || *s.ReadStartup || *s.Remaining {
		t.Fatalf("settings from cfg = %+v", s)
	}
	if d := st.AMS[0].Dryer; d == nil || d.Temp != 45 || d.Max != 45 {
		t.Fatalf("mixed PLA dryer = %+v", d)
	}
	if d := st.AMS[1].Dryer; d == nil || d.Temp != 85 || d.Max != 85 || d.Hours != 12 {
		t.Fatalf("AMS HT dryer = %+v", d)
	}
	if code, body := post("dry", `{"unit":0,"temp":65,"hours":8}`); code != 422 {
		t.Errorf("PLA at 65: %d %s", code, body)
	}
	if code, body := post("dry", `{"unit":128,"temp":80,"hours":6}`); code != 200 {
		t.Fatalf("dry: %d %s", code, body)
	}
	wantCommand(t, f.last(t, "print"), `{"command":"ams_filament_drying","ams_id":128,"mode":1,"filament":"PA-CF","temp":80,"duration":6,"humidity":0,"rotate_tray":false,"cooling_temp":150,"close_power_conflict":false}`)
	if u := wait(func(st PrinterStatus) bool { return st.AMS[1].Drying }).AMS[1]; u.DryLeft != 360 {
		t.Errorf("time left = %d", u.DryLeft)
	}
	if code, body := post("dry", `{"unit":128,"temp":0,"hours":0}`); code != 200 {
		t.Fatalf("stop: %d %s", code, body)
	}
	wantCommand(t, f.last(t, "print"), `{"command":"ams_filament_drying","ams_id":128,"mode":0,"filament":"","temp":0,"duration":0,"humidity":0,"rotate_tray":false,"cooling_temp":0,"close_power_conflict":false}`)
	wait(func(st PrinterStatus) bool { return !st.AMS[1].Drying })
	if code, body := post("load", `{"slot":"ams128.0"}`); code != 200 {
		t.Fatalf("load HT: %d %s", code, body)
	}
	wantCommand(t, f.last(t, "print"), `{"command":"ams_change_filament","target":128,"ams_id":128,"slot_id":0,"curr_temp":280,"tar_temp":280}`)
	if code, body := post("tag", `{"slot":"ams128.0"}`); code != 200 {
		t.Fatalf("tag HT: %d %s", code, body)
	}
	wantCommand(t, f.last(t, "print"), `{"command":"ams_get_rfid","ams_id":128,"slot_id":0}`)
}
