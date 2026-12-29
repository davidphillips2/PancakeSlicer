package main

import (
	"fmt"
	"strings"
	"testing"
)

const optionsReport = `{"gcode_state":"FAILED","print_error":83902476,"subtask_id":"77","home_flag":%d,"support_auto_recovery_step_loss":true,
 "xcam":{"printing_monitor":true,"halt_print_sensitivity":"high","first_layer_inspector":false,"buildplate_marker_detector":true},"ipcam":{"ipcam_record":"enable"}}`

func applyOptions(scope string, command, report map[string]any) {
	bits := map[string]int{"auto_recovery": 4, "sound_enable": 17, "filament_tangle_detect": 20, "nozzle_blob_detect": 24, "air_print_detect": 28}
	switch scope + "." + command["command"].(string) {
	case "print.clean_print_error":
		if command["subtask_id"] == report["subtask_id"] && command["print_error"] == report["print_error"] {
			report["print_error"] = 0
		}
	case "print.print_option":
		for key, bit := range bits {
			if on, ok := command[key].(bool); ok {
				flags := int64(report["home_flag"].(float64)) &^ (1 << bit)
				if on {
					flags |= 1 << bit
				}
				report["home_flag"] = float64(flags)
			}
		}
	case "xcam.xcam_control_set":
		report["xcam"].(map[string]any)[command["module_name"].(string)] = command["control"]
	case "camera.ipcam_record_set":
		report["ipcam"].(map[string]any)["ipcam_record"] = command["control"]
	}
}

func TestBambuPrintOptions(t *testing.T) {
	supported := 1<<18 | 1<<19 | 1<<25 | 1<<29
	f, post, wait := startFakeBambu(t, fmt.Sprintf(optionsReport, supported|1<<4|1<<17), applyOptions)
	st := wait(func(st PrinterStatus) bool { return st.Options != nil })
	want := map[string]bool{"auto_recovery": true, "prompt_sound": true, "tangle": false, "nozzle_clump": false, "air_print": false, "first_layer": false, "plate": true, "failure": true, "record": true}
	if fmt.Sprint(st.Options) != fmt.Sprint(want) {
		t.Fatalf("options = %v, want %v", st.Options, want)
	}
	for _, tc := range []struct {
		option, scope, want string
		value               int
	}{
		{"auto_recovery", "print", `{"command":"print_option","option":0,"auto_recovery":false}`, 0},
		{"prompt_sound", "print", `{"command":"print_option","sound_enable":false}`, 0},
		{"tangle", "print", `{"command":"print_option","filament_tangle_detect":true}`, 1},
		{"nozzle_clump", "print", `{"command":"print_option","nozzle_blob_detect":true}`, 1},
		{"air_print", "print", `{"command":"print_option","air_print_detect":true}`, 1},
		{"first_layer", "xcam", `{"command":"xcam_control_set","module_name":"first_layer_inspector","control":true,"enable":true,"print_halt":true}`, 1},
		{"plate", "xcam", `{"command":"xcam_control_set","module_name":"buildplate_marker_detector","control":false,"enable":false,"print_halt":true}`, 0},
		{"failure", "xcam", `{"command":"xcam_control_set","module_name":"printing_monitor","control":false,"enable":false,"print_halt":true,"halt_print_sensitivity":"high"}`, 0},
		{"record", "camera", `{"command":"ipcam_record_set","control":"disable"}`, 0},
	} {
		body := fmt.Sprintf(`{"control":"option","option":%q,"value":%d}`, tc.option, tc.value)
		if code, reply := post("device", body); code != 200 || !strings.Contains(reply, "confirmed") {
			t.Fatalf("%s: %d %s", body, code, reply)
		}
		wantCommand(t, f.last(t, tc.scope), tc.want)
	}
	sent := f.count()
	for _, body := range []string{`{"control":"option","option":"nope","value":1}`, `{"control":"option","option":"plate","value":3}`} {
		if code, reply := post("device", body); code != 422 {
			t.Errorf("%s: %d %s", body, code, reply)
		}
	}
	if f.count() != sent {
		t.Error("a refused request still reached the printer")
	}
}

func TestBambuClearError(t *testing.T) {
	f, post, wait := startFakeBambu(t, fmt.Sprintf(optionsReport, 0), applyOptions)
	if st := wait(func(st PrinterStatus) bool { return st.ErrorCode != 0 }); st.ErrorCode != 83902476 || len(st.Messages) != 1 {
		t.Fatalf("error = %d, messages = %v", st.ErrorCode, st.Messages)
	}
	if code, reply := post("control", `{"action":"clear_error"}`); code != 200 {
		t.Fatalf("clear: %d %s", code, reply)
	}
	wantCommand(t, f.last(t, "print"), `{"command":"clean_print_error","subtask_id":"77","print_error":83902476}`)
	wait(func(st PrinterStatus) bool { return st.ErrorCode == 0 && len(st.Messages) == 0 })
	if code, reply := post("control", `{"action":"clear_error"}`); code != 502 {
		t.Errorf("clear twice: %d %s", code, reply)
	}
}

func TestBambuOptionsNewProtocol(t *testing.T) {
	cfg := 1<<3 | 1<<12 | 2<<13 | 1<<15 | 1<<16 | 1<<22
	report := fmt.Sprintf(`{"gcode_state":"IDLE","cfg":"%x","fun":"%x","aux":"0","stat":"0","home_flag":0,"xcam":{"first_layer_inspector":false,"printing_monitor":false},"ipcam":{"ipcam_record":"disable"}}`, cfg, 1<<8|1<<9)
	f, post, wait := startFakeBambu(t, report, func(_ string, command, report map[string]any) {
		if command["module_name"] == "printing_monitor" {
			report["cfg"] = fmt.Sprintf("%x", cfg&^(1<<15))
		}
	})
	st := wait(func(st PrinterStatus) bool { return st.Options != nil })
	want := map[string]bool{"auto_recovery": true, "prompt_sound": true, "tangle": false, "first_layer": true, "failure": true, "record": true}
	if fmt.Sprint(st.Options) != fmt.Sprint(want) {
		t.Fatalf("options = %v, want %v", st.Options, want)
	}
	if code, reply := post("device", `{"control":"option","option":"failure","value":0}`); code != 200 {
		t.Fatalf("failure off: %d %s", code, reply)
	}
	if got := f.last(t, "xcam")["halt_print_sensitivity"]; got != "medium" {
		t.Errorf("sensitivity = %v, want medium", got)
	}
}
