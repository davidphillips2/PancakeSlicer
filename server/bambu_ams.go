package main

import (
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"math"
	"net/http"
	"strconv"
	"strings"
)

type AMSUnit struct {
	ID       int      `json:"id"`
	Kind     string   `json:"kind,omitempty"`
	Humidity *int     `json:"humidity,omitempty"`
	Temp     *float64 `json:"temp,omitempty"`
	Drying   bool     `json:"drying,omitempty"`
	DryLeft  int      `json:"dry_left_min,omitempty"`
	Dryer    *Dryer   `json:"dryer,omitempty"`
}

type Dryer struct {
	Min   int `json:"min"`
	Max   int `json:"max"`
	Temp  int `json:"temp"`
	Hours int `json:"hours"`

	filament string
	cooling  int
}

type AMSSettings struct {
	AutoRefill  *bool `json:"auto_refill,omitempty"`
	ReadInsert  *bool `json:"read_insert,omitempty"`
	ReadStartup *bool `json:"read_startup,omitempty"`
	Remaining   *bool `json:"remaining,omitempty"`
}

type dryPreset struct {
	idle, print      [2]int
	hours            [2]int
	softens, cooling int
}

var dryPresets = map[string]dryPreset{
	"PLA":  {idle: [2]int{45, 45}, print: [2]int{45, 45}, hours: [2]int{12, 12}, softens: 45, cooling: 50},
	"PHA":  {idle: [2]int{45, 45}, print: [2]int{45, 45}, hours: [2]int{12, 12}, softens: 45, cooling: 50},
	"PE":   {idle: [2]int{45, 45}, print: [2]int{45, 45}, hours: [2]int{12, 12}, softens: 45, cooling: 50},
	"EVA":  {idle: [2]int{45, 45}, print: [2]int{45, 45}, hours: [2]int{12, 12}, softens: 45, cooling: 50},
	"PP":   {idle: [2]int{60, 60}, print: [2]int{50, 50}, hours: [2]int{12, 12}, softens: 60, cooling: 55},
	"BVOH": {idle: [2]int{60, 60}, print: [2]int{45, 45}, hours: [2]int{12, 12}, softens: 65, cooling: 50},
	"PETG": {idle: [2]int{65, 65}, print: [2]int{55, 55}, hours: [2]int{12, 12}, softens: 75, cooling: 60},
	"TPU":  {idle: [2]int{65, 75}, print: [2]int{45, 45}, hours: [2]int{12, 18}, softens: 45, cooling: 50},
	"PVA":  {idle: [2]int{65, 85}, print: [2]int{65, 70}, hours: [2]int{12, 18}, softens: 75, cooling: 75},
	"ABS":  {idle: [2]int{65, 80}, print: [2]int{65, 75}, hours: [2]int{12, 8}, softens: 90, cooling: 80},
	"HIPS": {idle: [2]int{65, 80}, print: [2]int{65, 75}, hours: [2]int{12, 12}, softens: 90, cooling: 80},
	"ASA":  {idle: [2]int{65, 80}, print: [2]int{65, 80}, hours: [2]int{12, 8}, softens: 100, cooling: 85},
	"PC":   {idle: [2]int{65, 80}, print: [2]int{65, 80}, hours: [2]int{12, 8}, softens: 105, cooling: 90},
	"PA":   {idle: [2]int{65, 85}, print: [2]int{65, 85}, hours: [2]int{12, 12}, softens: 165, cooling: 150},
	"PPA":  {idle: [2]int{65, 85}, print: [2]int{65, 85}, hours: [2]int{12, 12}, softens: 165, cooling: 150},
	"PPS":  {idle: [2]int{65, 85}, print: [2]int{65, 85}, hours: [2]int{12, 12}, softens: 165, cooling: 150},
}

var dryAliases = map[string]string{"PCTG": "PETG", "PET": "PETG", "PAHT": "PA", "PA6": "PA", "PA12": "PA"}

func dryPresetFor(filament string) dryPreset {
	base := strings.ToUpper(strings.TrimSpace(filament))
	if end := strings.IndexAny(base, "- +"); end >= 0 {
		base = base[:end]
	}
	if preset, ok := dryPresets[cmpOr(dryAliases[base], base)]; ok {
		return preset
	}
	return dryPresets["PLA"]
}

func newDryer(kind string, filaments []string, printing bool) *Dryer {
	model, limit := 0, 65
	switch kind {
	case "ams-2-pro":
	case "ams-ht":
		model, limit = 1, 85
	default:
		return nil
	}
	d := &Dryer{Min: 45, Max: limit, Temp: limit, Hours: 12, cooling: 50}
	for i, filament := range filaments {
		preset := dryPresetFor(filament)
		temp, most := preset.idle[model], max(preset.idle[model], preset.softens)
		if printing {
			temp, most = preset.print[model], preset.print[model]
		}
		if i == 0 || temp < d.Temp {
			d.Temp, d.filament, d.cooling = temp, filament, preset.cooling
		}
		d.Max = min(d.Max, most)
		d.Hours = max(d.Hours, preset.hours[model])
	}
	return d
}

func hexBits(text string, start, count int) (int, bool) {
	digits := strings.TrimPrefix(strings.TrimPrefix(strings.TrimSpace(text), "0x"), "0X")
	if digits == "" {
		return 0, false
	}
	out := 0
	for bit := range count {
		at := len(digits) - 1 - (start+bit)/4
		if at < 0 {
			break
		}
		n, err := strconv.ParseUint(digits[at:at+1], 16, 8)
		if err != nil {
			return 0, false
		}
		out |= int(n>>((start+bit)%4)&1) << bit
	}
	return out, true
}

func hexFlag(text string, bit int) *bool {
	v, ok := hexBits(text, bit, 1)
	if !ok {
		return nil
	}
	return ptr(v == 1)
}

func intFlag(flags *int64, bit int) *bool {
	if flags == nil {
		return nil
	}
	return ptr(*flags>>bit&1 == 1)
}

func firstFlag(flags ...*bool) *bool {
	for _, f := range flags {
		if f != nil {
			return f
		}
	}
	return nil
}

func (b *bambuReport) newProtocol() bool {
	return b.Config != nil && b.Functions != "" && b.Aux != nil && b.Stat != nil
}

func (b *bambuReport) config() string {
	if b.newProtocol() {
		return *b.Config
	}
	return ""
}

func (b *bambuReport) amsSettings() *AMSSettings {
	if !b.unitsReported() || len(b.AMS.AMS) == 0 {
		return nil
	}
	cfg := b.config()
	s := &AMSSettings{
		AutoRefill:  firstFlag(hexFlag(cfg, 18), intFlag(b.HomeFlag, 10)),
		ReadInsert:  firstFlag(hexFlag(cfg, 0), b.AMS.ReadInsert),
		ReadStartup: firstFlag(hexFlag(cfg, 1), b.AMS.ReadStartup),
		Remaining:   firstFlag(hexFlag(cfg, 17), b.AMS.Remaining, intFlag(b.HomeFlag, 7)),
	}
	if b.RefillSupported != nil && !*b.RefillSupported {
		s.AutoRefill = nil
	}
	if b.RemainingSupported != nil && !*b.RemainingSupported {
		s.Remaining = nil
	}
	return s
}

func (b *bambuReport) amsUnits(trays []AMSTray, printing bool) []AMSUnit {
	if !b.unitsReported() {
		return nil
	}
	remote, _ := hexBits(b.Functions2, 5, 1)
	var out []AMSUnit
	for _, unit := range b.AMS.AMS {
		id, err := strconv.Atoi(unit.ID)
		if err != nil || id < 0 || id > 255 {
			continue
		}
		u := AMSUnit{ID: id}
		var filaments []string
		for _, tray := range trays {
			if tray.Kind == "external" || tray.AMS != id {
				continue
			}
			u.Kind = tray.Kind
			if tray.Type != "" {
				filaments = append(filaments, tray.Type)
			}
		}
		if v := bambuNumber(unit.HumidityRaw); v != nil && *v > 0 && *v <= 100 {
			u.Humidity = ptr(int(math.Round(*v)))
		}
		if v := bambuNumber(unit.Temp); v != nil && *v > 0 {
			u.Temp = v
		}
		if v := bambuNumber(unit.DryTime); v != nil && *v > 0 {
			u.DryLeft = int(math.Round(*v))
		}
		phase, _ := hexBits(unit.Info, 4, 4)
		u.Drying = u.DryLeft > 0 || remote == 1 && phase >= 1 && phase <= 4
		if remote == 1 {
			u.Dryer = newDryer(u.Kind, filaments, printing)
		}
		out = append(out, u)
	}
	return out
}

func (s *AMSSettings) command(control string, on bool) (map[string]any, error) {
	if s == nil {
		return nil, errors.New("The printer isn't reporting its AMS settings.")
	}
	current := map[string]*bool{"ams_auto_refill": s.AutoRefill, "ams_read_insert": s.ReadInsert, "ams_read_startup": s.ReadStartup, "ams_remaining": s.Remaining}
	if current[control] == nil {
		return nil, errors.New("This printer doesn't have that AMS setting.")
	}
	if control == "ams_auto_refill" {
		return map[string]any{"command": "print_option", "auto_switch_filament": on}, nil
	}
	want := func(name string) bool {
		if name == control {
			return on
		}
		return current[name] != nil && *current[name]
	}
	return map[string]any{"command": "ams_user_setting", "ams_id": -1, "startup_read_option": want("ams_read_startup"),
		"tray_read_option": want("ams_read_insert"), "calibrate_remain_flag": want("ams_remaining")}, nil
}

func (s *AMSSettings) shows(control string, on bool) bool {
	if s == nil {
		return false
	}
	v := map[string]*bool{"ams_auto_refill": s.AutoRefill, "ams_read_insert": s.ReadInsert, "ams_read_startup": s.ReadStartup, "ams_remaining": s.Remaining}[control]
	return v != nil && *v == on
}

func bambuLoadCommand(st PrinterStatus, tray AMSTray) map[string]any {
	middle := func(t AMSTray) int {
		if t.low <= 0 || t.high <= 0 {
			return 0
		}
		return (t.low + t.high) / 2
	}
	next := middle(tray)
	if next == 0 {
		next = 220
	}
	now := next
	for _, t := range st.Trays {
		if t.Active && middle(t) > 0 {
			now = middle(t)
		}
	}
	unit, slot, target := tray.AMS, tray.Slot, tray.ID
	switch {
	case tray.Kind == "external":
		slot = 0
		if !st.bambuNew {
			unit = 254
		}
		target = unit
	case tray.AMS >= 16:
		target = tray.AMS
	}
	return map[string]any{"command": "ams_change_filament", "target": target, "ams_id": unit, "slot_id": slot, "curr_temp": now, "tar_temp": next}
}

func bambuReadTagCommand(st PrinterStatus, tray AMSTray) map[string]any {
	if st.bambuNew || st.bambuNewAMS {
		return map[string]any{"command": "ams_get_rfid", "ams_id": tray.AMS, "slot_id": tray.Slot}
	}
	return map[string]any{"command": "gcode_line", "param": fmt.Sprintf("M620 R%d \n", tray.ID)}
}

func bambuDryCommand(unit AMSUnit, temp, hours int) (map[string]any, error) {
	if unit.Dryer == nil {
		return nil, errors.New("This AMS can't be dried from here.")
	}
	body := map[string]any{"command": "ams_filament_drying", "ams_id": unit.ID, "mode": 0, "filament": "", "temp": 0, "duration": 0,
		"humidity": 0, "rotate_tray": false, "cooling_temp": 0, "close_power_conflict": false}
	if hours == 0 {
		return body, nil
	}
	if hours < 0 || hours > 24 {
		return nil, errors.New("Drying time must be between 1 and 24 hours.")
	}
	if temp < unit.Dryer.Min || temp > unit.Dryer.Max {
		return nil, fmt.Errorf("%d °C is outside the drying range for what's loaded (%d–%d °C).", temp, unit.Dryer.Min, unit.Dryer.Max)
	}
	body["mode"], body["filament"], body["temp"], body["duration"], body["cooling_temp"] = 1, unit.Dryer.filament, temp, hours, unit.Dryer.cooling
	return body, nil
}

func acceptedOnly(_ bambuHeard, accepted bool) (CommandState, string, []any) {
	if accepted {
		return CommandConfirmed, "", nil
	}
	return CommandPending, "", nil
}

func (s *Server) amsAction(w http.ResponseWriter, r *http.Request, event, what string, in any, plan func(*PrinterConfig, PrinterStatus) (map[string]any, string, []any)) {
	p := s.sends.printer(r.PathValue("printer"))
	if p == nil || !p.capabilities().ams {
		s.noPrinter(w, r.PathValue("printer"), "printer_doesnt_have_bambu")
		return
	}
	if err := json.NewDecoder(http.MaxBytesReader(w, r.Body, 1<<10)).Decode(in); err != nil {
		fail(w, 400, "expected_ams_action")
		return
	}
	status, ok := s.sends.hub.current(p.Printer)
	if !ok || !status.Online {
		fail(w, 409, "hang_second_waiting_live")
		return
	}
	command, code, args := plan(p, status)
	if code != "" {
		status := 409
		if code == "bambu_controls_unprocessable" {
			status = 422
		}
		fail(w, status, code, args...)
		return
	}
	secret, err := p.secret()
	if err != nil {
		fail(w, 409, "bambu_tray_conflict", err.Error())
		return
	}
	if ok, retry := s.sends.allowBurst("device "+s.clientIP(r), deviceBurst, deviceRate); !ok {
		w.Header().Set("Retry-After", fmt.Sprint(min(retry, 86400)))
		fail(w, 429, "slow_down_too_many")
		return
	}
	ctx, cancel := context.WithTimeout(r.Context(), controlWait)
	defer cancel()
	result := s.runBambuCommand(ctx, p, secret, bambuCommand{scope: "print", body: command, codes: "control", what: what, judge: acceptedOnly})
	audit(map[string]any{"event": event, "printer": p.Printer, "request": in, "client": s.clientIP(r), "state": result.State, "error": result.Error})
	writeJSON(w, result.status(), result)
}

func reportedTray(st PrinterStatus, slot string) *AMSTray {
	for i := range st.Trays {
		if slotID(st.Trays[i]) == slot {
			return &st.Trays[i]
		}
	}
	return nil
}

func (st PrinterStatus) working() bool {
	return st.State == "printing" || st.State == "paused" || st.State == "busy"
}

func (s *Server) loadFilament(w http.ResponseWriter, r *http.Request) {
	var in struct {
		Slot string `json:"slot"`
	}
	s.amsAction(w, r, "ams_load", "loading filament", &in, func(p *PrinterConfig, st PrinterStatus) (map[string]any, string, []any) {
		if st.working() {
			return nil, "printer_busy_ams", []any{p.Name}
		}
		tray := reportedTray(st, in.Slot)
		if tray == nil {
			return nil, "only_ams_tray_reported", nil
		}
		if tray.Type == "" {
			return nil, "bambu_controls_unprocessable", []any{"Set this slot's filament before loading it."}
		}
		return bambuLoadCommand(st, *tray), "", nil
	})
}

func (s *Server) readTrayTag(w http.ResponseWriter, r *http.Request) {
	var in struct {
		Slot string `json:"slot"`
	}
	s.amsAction(w, r, "ams_read_tag", "reading the spool tag", &in, func(p *PrinterConfig, st PrinterStatus) (map[string]any, string, []any) {
		if st.working() {
			return nil, "printer_busy_ams", []any{p.Name}
		}
		tray := reportedTray(st, in.Slot)
		if tray == nil || tray.Kind == "external" {
			return nil, "only_ams_tray_reported", nil
		}
		for _, t := range st.Trays {
			if t.Active && (t.Extruder == nil || tray.Extruder == nil || *t.Extruder == *tray.Extruder) {
				return nil, "tag_filament_loaded", nil
			}
		}
		return bambuReadTagCommand(st, *tray), "", nil
	})
}

func (s *Server) dryFilament(w http.ResponseWriter, r *http.Request) {
	var in struct {
		Unit  int `json:"unit"`
		Temp  int `json:"temp"`
		Hours int `json:"hours"`
	}
	s.amsAction(w, r, "ams_dry", "the drying change", &in, func(p *PrinterConfig, st PrinterStatus) (map[string]any, string, []any) {
		for _, unit := range st.AMS {
			if unit.ID != in.Unit {
				continue
			}
			command, err := bambuDryCommand(unit, in.Temp, in.Hours)
			if err != nil {
				return nil, "bambu_controls_unprocessable", []any{err.Error()}
			}
			return command, "", nil
		}
		return nil, "only_ams_tray_reported", nil
	})
}
