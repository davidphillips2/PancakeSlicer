package main

import (
	"context"
	"encoding/json"
	"fmt"
	"io"
	"math"
	"net/http"
	"regexp"
	"strconv"
	"strings"
	"time"

	"github.com/OrcaSlicer/OrcaSlicer/server/resolve"
)

var trayColour = regexp.MustCompile(`^#[0-9A-Fa-f]{6}$`)
var trayMaterial = regexp.MustCompile(`^[A-Za-z0-9][A-Za-z0-9 +_-]{0,23}$`)
var trayInfoCode = regexp.MustCompile(`^[A-Za-z0-9_-]{1,32}$`)

var bambuMaterials = map[string]trayFilamentSettings{
	"PLA":     {kind: "PLA", id: "GFL99", low: 190, high: 240},
	"PLA-CF":  {kind: "PLA-CF", id: "GFL98", low: 210, high: 240},
	"PETG":    {kind: "PETG", id: "GFG99", low: 220, high: 270},
	"PETG-CF": {kind: "PETG-CF", id: "GFG98", low: 240, high: 270},
	"ABS":     {kind: "ABS", id: "GFB99", low: 240, high: 280},
	"ASA":     {kind: "ASA", id: "GFB98", low: 240, high: 280},
	"TPU":     {kind: "TPU", id: "GFU99", low: 200, high: 250},
	"PA":      {kind: "PA", id: "GFN99", low: 250, high: 300},
	"PA-CF":   {kind: "PA-CF", id: "GFN98", low: 260, high: 300},
	"PC":      {kind: "PC", id: "GFC99", low: 250, high: 300},
	"PVA":     {kind: "PVA", id: "GFS99", low: 190, high: 230},
	"HIPS":    {kind: "HIPS", id: "GFS98", low: 220, high: 260},
}

func trayMaterialSettings(rawType, rawIdx string, minTemp, maxTemp *int) (trayFilamentSettings, error) {
	kind := strings.TrimSpace(rawType)
	if !trayMaterial.MatchString(kind) {
		return trayFilamentSettings{}, fmt.Errorf("Invalid filament material type %q.", rawType)
	}
	settings, ok := bambuMaterials[strings.ToUpper(kind)]
	if !ok {
		settings = trayFilamentSettings{kind: kind, low: 190, high: 240}
	}
	if idx := strings.TrimSpace(rawIdx); idx != "" {
		if !trayInfoCode.MatchString(idx) {
			return trayFilamentSettings{}, fmt.Errorf("Invalid tray_info_idx %q.", rawIdx)
		}
		settings.id = idx
	}
	if minTemp != nil {
		if *minTemp <= 0 || *minTemp > 500 {
			return trayFilamentSettings{}, fmt.Errorf("Nozzle min temperature %d °C is out of range.", *minTemp)
		}
		settings.low = *minTemp
	}
	if maxTemp != nil {
		if *maxTemp <= 0 || *maxTemp > 500 {
			return trayFilamentSettings{}, fmt.Errorf("Nozzle max temperature %d °C is out of range.", *maxTemp)
		}
		settings.high = *maxTemp
	}
	if settings.low > settings.high {
		return trayFilamentSettings{}, fmt.Errorf("Nozzle temperature range %d to %d °C is backwards.", settings.low, settings.high)
	}
	return settings, nil
}

type trayWanted struct {
	colour, kind, id string
	external         bool
}

func (w trayWanted) shownBy(tr AMSTray) bool {
	return strings.EqualFold(tr.Color, w.colour) && strings.EqualFold(tr.Type, w.kind) && (w.id == "" || tr.FilamentID == w.id)
}

func (w trayWanted) judge(slot, name string) func(bambuHeard, bool) (CommandState, string, []any) {
	return func(r bambuHeard, accepted bool) (CommandState, string, []any) {
		if !r.trays && !w.external {
			return CommandPending, "", nil
		}
		for _, tr := range r.state {
			if slotID(tr) != slot {
				continue
			}
			if w.shownBy(tr) {
				return CommandConfirmed, "", nil
			}
			if r.trays && (r.full || accepted && !w.external) {
				return CommandRejected, "tray_contradicted", []any{name, cmpOr(tr.Type, "empty"), tr.Color, w.kind, w.colour}
			}
			break
		}
		return CommandPending, "", nil
	}
}

func (s *Server) setTray(w http.ResponseWriter, r *http.Request) {
	p := s.sends.printer(r.PathValue("printer"))
	if p == nil || !p.capabilities().ams {
		s.noPrinter(w, r.PathValue("printer"), "printer_doesnt_have_bambu")
		return
	}
	var body struct {
		Slot          string `json:"slot"`
		Colour        string `json:"colour"`
		Color         string `json:"color"`
		Filament      string `json:"filament"`
		Type          string `json:"type"`
		TrayInfoIdx   string `json:"tray_info_idx"`
		NozzleTempMin *int   `json:"nozzle_temp_min"`
		NozzleTempMax *int   `json:"nozzle_temp_max"`
	}
	if raw, err := io.ReadAll(http.MaxBytesReader(w, r.Body, 1<<10)); err != nil || json.Unmarshal(raw, &body) != nil || body.Slot == "" {
		fail(w, 400, "expected_slot_ams_unit")
		return
	}
	rawColour := cmpOr(body.Colour, body.Color)
	if !trayColour.MatchString(rawColour) {
		fail(w, 400, "expected_slot_ams_unit")
		return
	}
	status, ok := s.sends.hub.current(p.Printer)
	if !ok || !status.Online {
		fail(w, 409, "isnt_reporting_cant_swap", p.Name)
		return
	}
	var tray *AMSTray
	for i := range status.Trays {
		if slotID(status.Trays[i]) == body.Slot {
			tray = &status.Trays[i]
		}
	}
	if tray == nil {
		fail(w, 409, "only_ams_tray_reported")
		return
	}
	var (
		settings trayFilamentSettings
		err      error
		wantID   string
	)
	if body.Filament != "" {
		settings, err = s.trayFilament(p.Printer, body.Filament)
		wantID = settings.id
	} else if strings.TrimSpace(body.Type) != "" {
		settings, err = trayMaterialSettings(body.Type, body.TrayInfoIdx, body.NozzleTempMin, body.NozzleTempMax)
	} else {
		settings, err = s.trayFilament(p.Printer, "")
	}
	if err != nil {
		fail(w, 422, "tray_filament_invalid", err.Error())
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
	colour := strings.ToUpper(strings.TrimPrefix(rawColour, "#"))
	want := trayWanted{colour: "#" + colour, kind: settings.kind, id: wantID, external: tray.Kind == "external"}
	amsID, trayID := tray.AMS, tray.Slot
	if want.external {
		amsID, trayID = 255, 254
		if tray.Extruder != nil {
			amsID = tray.AMS
		}
	}
	command := map[string]any{"command": "ams_filament_setting", "ams_id": amsID, "tray_id": trayID, "slot_id": tray.Slot,
		"tray_info_idx": settings.id, "setting_id": "", "tray_color": colour + "FF", "tray_type": settings.kind,
		"nozzle_temp_min": settings.low, "nozzle_temp_max": settings.high}
	ctx, cancel := context.WithTimeout(r.Context(), 20*time.Second)
	defer cancel()
	audit(map[string]any{"event": "ams_tray_setting", "printer": p.Printer, "slot": body.Slot, "colour": "#" + colour, "type": settings.kind, "client": s.clientIP(r)})
	result := s.runBambuCommand(ctx, p, secret, bambuCommand{scope: "print", body: command, codes: "tray", what: "the tray change",
		judge: want.judge(body.Slot, p.Name)})
	if st, ok := s.sends.hub.current(p.Printer); ok {
		result.Trays = st.Trays
	}
	writeJSON(w, result.status(), result)
}

func (s *Server) unloadFilament(w http.ResponseWriter, r *http.Request) {
	p := s.sends.printer(r.PathValue("printer"))
	if p == nil || !p.capabilities().ams {
		s.noPrinter(w, r.PathValue("printer"), "printer_doesnt_have_bambu")
		return
	}
	status, ok := s.sends.hub.current(p.Printer)
	if !ok || !status.Online {
		fail(w, 409, "hang_second_waiting_live")
		return
	}
	if status.State == "printing" || status.State == "paused" || status.State == "busy" {
		fail(w, 409, "printer_busy_unload", p.Name)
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
	result := s.runBambuCommand(ctx, p, secret, bambuCommand{
		scope: "print",
		body:  map[string]any{"command": "unload_filament"},
		codes: "control",
		what:  "unloading filament",
		judge: func(_ bambuHeard, accepted bool) (CommandState, string, []any) {
			if accepted {
				return CommandConfirmed, "", nil
			}
			return CommandPending, "", nil
		},
	})
	audit(map[string]any{"event": "ams_unload", "printer": p.Printer, "client": s.clientIP(r), "state": result.State, "error": result.Error})
	if st, ok := s.sends.hub.current(p.Printer); ok {
		result.Trays = st.Trays
	}
	writeJSON(w, result.status(), result)
}

type trayFilamentSettings struct {
	kind, id  string
	low, high int
}

func (s *Server) trayFilament(printerID, filamentID string) (trayFilamentSettings, error) {
	lib, err := s.libraryDocument()
	if err != nil {
		return trayFilamentSettings{}, err
	}
	printer, f := lib.Printers[printerID], lib.Filament(filamentID)
	if printer == nil || f == nil || !f.Live() {
		return trayFilamentSettings{}, fmt.Errorf("Pick a filament for this slot first so the printer's tray knows what it's holding!")
	}
	resolved, err := s.catalog.Profile(lib, printerID, resolve.Ask{Type: "filament", ID: f.ID})
	if err != nil {
		return trayFilamentSettings{}, fmt.Errorf("Oops, couldn't send %s to the printer: %w", f.Name, err)
	}
	value := func(key string) string { return strings.TrimSpace(resolve.FirstConfigText(resolved.Values[key])) }
	number := func(key, label string) (int, error) {
		text := value(key)
		n, err := strconv.ParseFloat(text, 64)
		if err != nil || math.IsNaN(n) || n <= 0 || n > 500 {
			return 0, fmt.Errorf("%s's %s is %q, which isn't a nozzle temperature the printer can take. Fix it in the filament's settings first.", f.Name, label, text)
		}
		return int(math.Round(n)), nil
	}
	id := value("filament_id")
	if id == "" {
		id = s.catalog.Resolve("filaments", f.Product, printer.Nozzles[0].Variant).FilamentID
	}
	out := trayFilamentSettings{kind: value("filament_type"), id: s.bambuFilamentID(id)}
	if out.kind == "" {
		return out, fmt.Errorf("%s doesn't have a filament type to send to the printer.", f.Name)
	}
	if out.low, err = number("nozzle_temperature_range_low", "lowest nozzle temperature"); err != nil {
		return out, err
	}
	if out.high, err = number("nozzle_temperature_range_high", "highest nozzle temperature"); err != nil {
		return out, err
	}
	if out.low > out.high {
		return out, fmt.Errorf("%s's nozzle temperature range runs from %d to %d °C, backwards. Fix it in the filament's settings first.", f.Name, out.low, out.high)
	}
	return out, nil
}
