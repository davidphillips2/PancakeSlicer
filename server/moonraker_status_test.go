package main

import (
	"context"
	"encoding/json"
	"fmt"
	"io"
	"net/http"
	"net/http/httptest"
	"net/url"
	"sync"
	"testing"
)

type fakeMoonraker struct {
	mu      sync.Mutex
	objects []string
	status  map[string]any
	scripts []string
}

func (f *fakeMoonraker) ServeHTTP(w http.ResponseWriter, r *http.Request) {
	f.mu.Lock()
	defer f.mu.Unlock()
	switch r.URL.Path {
	case "/printer/objects/list":
		json.NewEncoder(w).Encode(map[string]any{"result": map[string]any{"objects": f.objects}})
	case "/printer/objects/query":
		out := map[string]any{}
		for name := range r.URL.Query() {
			if v, ok := f.status[name]; ok {
				out[name] = v
			}
		}
		json.NewEncoder(w).Encode(map[string]any{"result": map[string]any{"status": out}})
	case "/printer/gcode/script":
		var body struct {
			Script string `json:"script"`
		}
		raw, _ := io.ReadAll(r.Body)
		json.Unmarshal(raw, &body)
		f.scripts = append(f.scripts, body.Script)
		fmt.Fprint(w, `{"result":"ok"}`)
	default:
		http.NotFound(w, r)
	}
}

func qidiQ2Moonraker() *fakeMoonraker {
	return &fakeMoonraker{
		objects: []string{"print_stats", "virtual_sdcard", "display_status", "extruder", "heater_bed", "configfile",
			"heater_generic chamber", "temperature_sensor Chamber_Thermal_Protection_Sensor", "gcode_macro M141",
			"fan_generic cooling_fan", "fan_generic auxiliary_cooling_fan", "fan_generic chamber_circulation_fan",
			"controller_fan chamber_fan", "heater_fan hotend_fan"},
		status: map[string]any{
			"print_stats":            map[string]any{"state": "standby"},
			"extruder":               map[string]any{"temperature": 25.0, "target": 0.0},
			"heater_bed":             map[string]any{"temperature": 24.0, "target": 0.0},
			"heater_generic chamber": map[string]any{"temperature": 46.8, "target": 55.0},
			"temperature_sensor Chamber_Thermal_Protection_Sensor": map[string]any{"temperature": 51.0},
			"fan_generic cooling_fan":                              map[string]any{"speed": 0.5},
			"fan_generic auxiliary_cooling_fan":                    map[string]any{"speed": 0.0},
			"fan_generic chamber_circulation_fan":                  map[string]any{"speed": 1.0},
			"controller_fan chamber_fan":                           map[string]any{"speed": 1.0},
			"configfile": map[string]any{"settings": map[string]any{
				"heater_generic chamber": map[string]any{"min_temp": -100.0, "max_temp": 70.0},
			}},
		},
	}
}

func moonrakerSession(t *testing.T, f *fakeMoonraker) (*hostSession, *url.URL, *PrinterConfig) {
	t.Helper()
	server := httptest.NewServer(f)
	t.Cleanup(server.Close)
	base, err := url.Parse(server.URL)
	if err != nil {
		t.Fatal(err)
	}
	p := &PrinterConfig{Kind: "moonraker", URL: server.URL}
	return &hostSession{client: server.Client(), printer: p}, base, p
}

func TestMoonrakerChamberAndFans(t *testing.T) {
	h, base, _ := moonrakerSession(t, qidiQ2Moonraker())
	st, err := statusMoonraker(context.Background(), h, base)
	if err != nil {
		t.Fatal(err)
	}
	if st.Chamber == nil || st.Chamber.Actual != 46.8 || st.Chamber.Target != 55 {
		t.Fatalf("chamber = %+v, want 46.8/55 from heater_generic chamber", st.Chamber)
	}
	want := map[string]float64{"cooling_fan": 50, "auxiliary_cooling_fan": 0, "chamber_circulation_fan": 100}
	if len(st.Fans) != len(want) {
		t.Fatalf("fans = %v, want only the settable fans %v", st.Fans, want)
	}
	for name, speed := range want {
		if got, ok := st.Fans[name]; !ok || got != speed {
			t.Errorf("fan %q = %v (present %v), want %v", name, got, ok, speed)
		}
	}
	if st.Controls == nil || st.Controls.Chamber == nil || st.Controls.Chamber.Min != 0 || st.Controls.Chamber.Max != 70 {
		t.Fatalf("chamber control = %+v, want 0..70 from configfile", st.Controls)
	}
	for name := range want {
		if c, ok := st.Controls.Fans[name]; !ok || c.Max != 100 || !c.Modern {
			t.Errorf("fan control %q = %+v, want 0..100", name, c)
		}
	}
}

func TestMoonrakerPartFanAndSensorOnlyChamber(t *testing.T) {
	f := &fakeMoonraker{
		objects: []string{"print_stats", "extruder", "heater_bed", "fan", "temperature_sensor chamber", "heater_fan hotend_fan"},
		status: map[string]any{
			"print_stats":                map[string]any{"state": "standby"},
			"fan":                        map[string]any{"speed": 0.3},
			"temperature_sensor chamber": map[string]any{"temperature": 31.2},
		},
	}
	h, base, _ := moonrakerSession(t, f)
	st, err := statusMoonraker(context.Background(), h, base)
	if err != nil {
		t.Fatal(err)
	}
	if st.Chamber == nil || st.Chamber.Actual != 31.2 || st.Chamber.Target != 0 {
		t.Fatalf("chamber = %+v, want 31.2 from the sensor", st.Chamber)
	}
	if st.Controls == nil || st.Controls.Chamber != nil {
		t.Fatalf("a sensor-only chamber must not be settable: %+v", st.Controls)
	}
	if st.Fans["part"] != 30 || len(st.Fans) != 1 {
		t.Fatalf("fans = %v, want part fan at 30%%", st.Fans)
	}
}

func TestMoonrakerFanAndChamberControls(t *testing.T) {
	f := qidiQ2Moonraker()
	f.objects = append(f.objects, "fan")
	f.status["fan"] = map[string]any{"speed": 0.0}
	h, base, _ := moonrakerSession(t, f)
	st, err := statusMoonraker(context.Background(), h, base)
	if err != nil {
		t.Fatal(err)
	}
	for _, tc := range []struct {
		in   bambuControlRequest
		want string
	}{
		{bambuControlRequest{Control: "fan", Fan: "cooling_fan", Value: ptr(40)}, "SET_FAN_SPEED FAN=cooling_fan SPEED=0.4"},
		{bambuControlRequest{Control: "fan", Fan: "part", Value: ptr(100)}, "M106 S255"},
		{bambuControlRequest{Control: "chamber", Value: ptr(50)}, "M141 S50"},
	} {
		script, err := moonrakerControlScript(st, tc.in)
		if err != nil || script != tc.want {
			t.Errorf("%s %s = %q, %v; want %q", tc.in.Control, tc.in.Fan, script, err, tc.want)
		}
	}
	for _, bad := range []bambuControlRequest{
		{Control: "fan", Fan: "hotend_fan", Value: ptr(50)},
		{Control: "fan", Fan: "cooling_fan", Value: ptr(101)},
		{Control: "chamber", Value: ptr(71)},
		{Control: "chamber"},
	} {
		if script, err := moonrakerControlScript(st, bad); err == nil {
			t.Errorf("%+v was accepted as %q", bad, script)
		}
	}

	f.objects = []string{"print_stats", "extruder", "heater_bed", "heater_generic chamber", "configfile"}
	h, base, _ = moonrakerSession(t, f)
	if st, err = statusMoonraker(context.Background(), h, base); err != nil {
		t.Fatal(err)
	}
	if script, err := moonrakerControlScript(st, bambuControlRequest{Control: "chamber", Value: ptr(45)}); err != nil || script != "SET_HEATER_TEMPERATURE HEATER=chamber TARGET=45" {
		t.Errorf("chamber without M141 = %q, %v", script, err)
	}
}
