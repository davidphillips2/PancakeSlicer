package main

import "errors"

type bambuXcam struct {
	Config     *int64 `json:"cfg"`
	Monitor    *bool  `json:"printing_monitor"`
	Spaghetti  *bool  `json:"spaghetti_detector"`
	Level      string `json:"halt_print_sensitivity"`
	FirstLayer *bool  `json:"first_layer_inspector"`
	Plate      *bool  `json:"buildplate_marker_detector"`
}

var bambuPrintOptions = map[string]string{
	"prompt_sound": "sound_enable",
	"tangle":       "filament_tangle_detect",
	"nozzle_clump": "nozzle_blob_detect",
	"air_print":    "air_print_detect",
}

var bambuXcamOptions = map[string]string{
	"first_layer": "first_layer_inspector",
	"plate":       "buildplate_marker_detector",
	"failure":     "printing_monitor",
}

func (b *bambuReport) options() (map[string]bool, string) {
	out, cfg, fun := map[string]bool{}, b.config(), ""
	if b.newProtocol() {
		fun = b.Functions
	}
	set := func(name string, supported bool, values ...*bool) {
		if value := firstFlag(values...); supported && value != nil {
			out[name] = *value
		}
	}
	yes := func(flags ...*bool) bool { f := firstFlag(flags...); return f != nil && *f }
	set("auto_recovery", b.RecoverySupported == nil || *b.RecoverySupported, hexFlag(cfg, 16), intFlag(b.HomeFlag, 4))
	set("prompt_sound", yes(b.SoundSupported, hexFlag(fun, 8), intFlag(b.HomeFlag, 18)), hexFlag(cfg, 22), intFlag(b.HomeFlag, 17))
	set("tangle", yes(b.TangleSupported, hexFlag(fun, 9), intFlag(b.HomeFlag, 19)), hexFlag(cfg, 23), intFlag(b.HomeFlag, 20))
	set("nozzle_clump", yes(hexFlag(fun, 13), intFlag(b.HomeFlag, 25)), hexFlag(cfg, 24), intFlag(b.HomeFlag, 24))
	set("air_print", yes(intFlag(b.HomeFlag, 29)), intFlag(b.HomeFlag, 28))
	level := ""
	if x := b.Xcam; x != nil {
		set("first_layer", x.FirstLayer != nil, hexFlag(cfg, 12), x.FirstLayer)
		set("plate", x.Plate != nil, x.Plate)
		set("failure", x.Monitor != nil || x.Spaghetti != nil || x.Config != nil, hexFlag(cfg, 15), x.Monitor, x.Spaghetti)
		level = x.Level
	}
	if n, ok := hexBits(cfg, 13, 2); ok {
		level = []string{"never_halt", "low", "medium", "high"}[n]
	}
	if b.Camera != nil && (b.Camera.Record == "enable" || b.Camera.Record == "disable") {
		set("record", true, hexFlag(cfg, 3), ptr(b.Camera.Record == "enable"))
	}
	if len(out) == 0 {
		return nil, ""
	}
	return out, level
}

func bambuOptionCommand(st PrinterStatus, option string, value int) (string, map[string]any, error) {
	if _, ok := st.Options[option]; !ok {
		return "", nil, errors.New("This printer doesn't have that option.")
	}
	if value != 0 && value != 1 {
		return "", nil, errors.New("Print options must be 0 (off) or 1 (on).")
	}
	on := value == 1
	if key := bambuPrintOptions[option]; key != "" {
		return "print", map[string]any{"command": "print_option", key: on}, nil
	}
	if module := bambuXcamOptions[option]; module != "" {
		body := map[string]any{"command": "xcam_control_set", "module_name": module, "control": on, "enable": on, "print_halt": true}
		if option == "failure" {
			body["halt_print_sensitivity"] = cmpOr(st.failureLevel, "medium")
		}
		return "xcam", body, nil
	}
	if option == "record" {
		return "camera", map[string]any{"command": "ipcam_record_set", "control": map[bool]string{true: "enable", false: "disable"}[on]}, nil
	}
	return "print", map[string]any{"command": "print_option", "option": value, "auto_recovery": on}, nil
}
