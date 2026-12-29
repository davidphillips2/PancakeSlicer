package main

import (
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"math"
	"net/http"
	"regexp"
	"slices"
	"strings"
	"time"
)

const zOffsetStep = 100

func (st PrinterStatus) tune(in bambuControlRequest) (BambuControl, error) {
	missing := errors.New("This printer doesn't offer that control right now.")
	if st.Controls == nil || in.Value == nil {
		return BambuControl{}, missing
	}
	c := map[string]*BambuControl{"speed_percent": st.Controls.Speed, "flow_percent": st.Controls.Flow, "z_offset": st.Controls.ZOffset}[in.Control]
	if c == nil {
		return BambuControl{}, missing
	}
	value := *in.Value
	if len(c.Choices) > 0 && !slices.Contains(c.Choices, value) {
		return BambuControl{}, fmt.Errorf("%d%% isn't one of this printer's speeds.", value)
	}
	if value < c.Min || value > c.Max {
		if in.Control == "z_offset" {
			return BambuControl{}, fmt.Errorf("Move the Z offset by %.1f mm or less at a time.", float64(zOffsetStep)/1000)
		}
		return BambuControl{}, fmt.Errorf("%d%% is outside the supported range (%d–%d%%).", value, c.Min, c.Max)
	}
	return *c, nil
}

func (in bambuControlRequest) tuning() bool {
	return in.Control == "speed_percent" || in.Control == "flow_percent" || in.Control == "z_offset"
}

func applyMoonrakerMove(st *PrinterStatus, controls *BambuControls, raw json.RawMessage) {
	var move struct {
		Speed  *float64  `json:"speed_factor"`
		Flow   *float64  `json:"extrude_factor"`
		Origin []float64 `json:"homing_origin"`
	}
	if len(raw) == 0 || decodeLoose(raw, &move) != nil {
		return
	}
	percent := func(command string) func(int) string {
		return func(v int) string { return fmt.Sprintf("%s S%d", command, v) }
	}
	if move.Speed != nil {
		st.SpeedPercent = ptr(int(math.Round(*move.Speed * 100)))
		controls.Speed = &BambuControl{Min: 10, Max: 300, script: percent("M220")}
	}
	if move.Flow != nil {
		st.FlowPercent = ptr(int(math.Round(*move.Flow * 100)))
		controls.Flow = &BambuControl{Min: 50, Max: 150, script: percent("M221")}
	}
	if len(move.Origin) > 2 {
		now := int(math.Round(move.Origin[2] * 1000))
		st.ZOffset = ptr(now)
		if st.inPrint() {
			controls.ZOffset = &BambuControl{Min: now - zOffsetStep, Max: now + zOffsetStep, script: func(v int) string {
				return fmt.Sprintf("SET_GCODE_OFFSET Z=%.3f MOVE=1", float64(v)/1000)
			}}
		}
	}
}

var macroName = regexp.MustCompile(`^[A-Za-z][A-Za-z0-9_]*$`)
var numberedMacro = regexp.MustCompile(`^[A-Za-z][0-9]+$`)

func shownMacro(name string) bool {
	return macroName.MatchString(name) && !numberedMacro.MatchString(name) && !slices.Contains([]string{"PAUSE", "RESUME", "CANCEL_PRINT", "SDCARD_PRINT_FILE"}, strings.ToUpper(name))
}

func (s *Server) runMacro(w http.ResponseWriter, r *http.Request) {
	p := s.sends.printer(r.PathValue("printer"))
	if p == nil || !p.capabilities().macros {
		s.noPrinter(w, r.PathValue("printer"), "printer_has_no_macros")
		return
	}
	var in struct {
		Name string `json:"name"`
	}
	if err := json.NewDecoder(http.MaxBytesReader(w, r.Body, 1<<10)).Decode(&in); err != nil {
		fail(w, 400, "expected_macro_name")
		return
	}
	status, ok := s.sends.hub.current(p.Printer)
	if !ok || !status.Online {
		fail(w, 409, "hang_second_waiting_live")
		return
	}
	if !slices.Contains(status.Macros, in.Name) {
		fail(w, 422, "macro_unknown", in.Name)
		return
	}
	secret, err := p.secret()
	if err != nil {
		fail(w, 409, "bambu_controls_conflict", err.Error())
		return
	}
	if ok, retry := s.sends.allowBurst("device "+s.clientIP(r), deviceBurst, deviceRate); !ok {
		w.Header().Set("Retry-After", fmt.Sprint(min(retry, 86400)))
		fail(w, 429, "slow_down_too_many")
		return
	}
	ctx, cancel := context.WithTimeout(r.Context(), macroWait)
	defer cancel()
	h, base, err := httpSession(ctx, p, secret)
	if err == nil {
		body, _ := json.Marshal(map[string]string{"script": in.Name})
		_, err = h.call(ctx, "POST", base.JoinPath("printer/gcode/script").String(), body, nil)
	}
	running := err != nil && errors.Is(ctx.Err(), context.DeadlineExceeded)
	text := ""
	if err != nil && !running {
		text = redact(err.Error(), secret)
	}
	audit(map[string]any{"event": "printer_macro", "printer": p.Printer, "macro": in.Name, "client": s.clientIP(r), "error": text})
	if text != "" {
		fail(w, 502, "bambu_controls_upstream", text)
		return
	}
	s.sends.hub.poke(p.Printer)
	writeJSON(w, 200, map[string]bool{"running": running})
}

var macroWait = 5 * time.Second
