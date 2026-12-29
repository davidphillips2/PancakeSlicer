package main

import (
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"net/http"
	"net/url"
	"slices"
	"strings"
	"time"
	"unicode"
)

type gcodeDriver interface {
	gcode(ctx context.Context, s *Server, p *PrinterConfig, secret string, lines []string) (*gcodeReply, error)
}

type gcodeReply struct {
	Printer  string       `json:"printer"`
	Kind     string       `json:"kind"`
	State    CommandState `json:"state" doc:"confirmed when the printer acknowledged the commands, running when it was still working when the wait ended, sent when this connection has no acknowledgement"`
	Commands int          `json:"commands"`
	Output   []string     `json:"output,omitempty" doc:"What the printer answered, when the connection reports it"`
}

type gcodeRequest struct {
	Gcode    string   `json:"gcode,omitempty" doc:"One or more lines of G-code or Klipper commands"`
	Commands []string `json:"commands,omitempty" doc:"The same as a list, instead of gcode"`
	Force    bool     `json:"force,omitempty" doc:"Send even while the printer is printing or paused"`
	Wait     *int     `json:"wait_s,omitempty" doc:"Seconds to wait for the commands to finish, 1 to 60 (default 10)"`
}

const (
	CommandSent    CommandState = "sent"
	CommandRunning CommandState = "running"
	gcodeMaxLines               = 200
	gcodeMaxBytes               = 32 << 10
)

func (in gcodeRequest) lines() ([]string, error) {
	if (in.Gcode == "") == (len(in.Commands) == 0) {
		return nil, errors.New("Send gcode or commands, not both.")
	}
	text := in.Gcode
	if text == "" {
		text = strings.Join(in.Commands, "\n")
	}
	out := []string{}
	for _, line := range strings.Split(strings.ReplaceAll(text, "\r\n", "\n"), "\n") {
		line = strings.TrimSpace(line)
		if strings.IndexFunc(line, func(r rune) bool { return r != '\t' && unicode.IsControl(r) }) >= 0 {
			return nil, errors.New("G-code can't contain control characters.")
		}
		if line != "" && !strings.HasPrefix(line, ";") {
			out = append(out, line)
		}
	}
	switch {
	case len(out) == 0:
		return nil, errors.New("There's no command in that G-code.")
	case len(out) > gcodeMaxLines:
		return nil, fmt.Errorf("Send at most %d lines at a time. Print longer G-code as a file.", gcodeMaxLines)
	}
	return out, nil
}

var harmlessWords = []string{"M112", "M105", "M114", "M115", "M119", "M27", "EMERGENCY_STOP", "STATUS", "GET_POSITION", "QUERY_ENDSTOPS"}

func harmlessGcode(lines []string) bool {
	return !slices.ContainsFunc(gcodeWords(lines), func(word string) bool { return !slices.Contains(harmlessWords, strings.ToUpper(word)) })
}

func gcodeWords(lines []string) []string {
	words := []string{}
	for _, line := range lines {
		if word := logPrefix(strings.Fields(line)[0], 40); !slices.Contains(words, word) {
			words = append(words, word)
		}
	}
	return words
}

func (s *Server) printerGcode(w http.ResponseWriter, r *http.Request) {
	key := r.PathValue("printer")
	p := s.sends.printer(key)
	if p == nil {
		s.noPrinter(w, key, "printer_doesnt_have_network_2")
		return
	}
	credentials := apiLink(w, r, "printer-connections", key, "credentials")
	refuse := func(status int, code string, args ...any) {
		f := newFailure(code, args...)
		writeJSON(w, status, map[string]any{"error": f.Error, "code": f.Code, "step": f.Step, "kind": p.Kind, "credentials_endpoint": credentials})
	}
	driver, ok := p.driver().(gcodeDriver)
	if !ok {
		refuse(422, "gcode_unsupported", p.capabilities().label)
		return
	}
	var in gcodeRequest
	raw, err := io.ReadAll(http.MaxBytesReader(w, r.Body, gcodeMaxBytes))
	if err != nil {
		fail(w, 413, "gcode_invalid", fmt.Sprintf("Send at most %d KB of G-code at a time.", gcodeMaxBytes>>10))
		return
	}
	if json.Unmarshal(raw, &in) != nil {
		fail(w, 400, "gcode_invalid", `Send {"gcode": "M105"} or {"commands": ["G28", "M105"]}.`)
		return
	}
	lines, err := in.lines()
	if err != nil {
		fail(w, 400, "gcode_invalid", err.Error())
		return
	}
	wait := 10
	if in.Wait != nil {
		wait = max(1, min(*in.Wait, 60))
	}
	secret, err := p.secret()
	if err != nil {
		fail(w, 409, "printer_store_conflict", err.Error())
		return
	}
	if ok, retry := s.sends.allowBurst("device "+s.clientIP(r), deviceBurst, deviceRate); !ok {
		w.Header().Set("Retry-After", fmt.Sprint(min(retry, 86400)))
		fail(w, 429, "slow_down_too_many")
		return
	}
	defer s.sends.hub.subscribe()()
	if !in.Force && !harmlessGcode(lines) {
		status, _ := s.sends.hub.watched(r.Context(), p.Printer, 5*time.Second, func(st PrinterStatus) bool { return st.State != "connecting" })
		if status.Online && status.inPrint() {
			refuse(409, "gcode_printer_busy", p.Name, status.State)
			return
		}
	}
	_ = http.NewResponseController(w).SetReadDeadline(time.Time{})
	ctx, cancel := context.WithTimeout(r.Context(), time.Duration(wait)*time.Second)
	defer cancel()
	reply, err := driver.gcode(ctx, s, p, secret, lines)
	text := ""
	if err != nil {
		text = redact(err.Error(), secret)
	}
	audit(map[string]any{"event": "printer_gcode", "printer": p.Printer, "kind": p.Kind, "commands": gcodeWords(lines), "lines": len(lines), "forced": in.Force, "client": s.clientIP(r), "error": text})
	if err != nil {
		var refused *gcodeRefusal
		if errors.As(err, &refused) {
			writeJSON(w, 502, map[string]any{"error": refused.failure.Error, "code": refused.failure.Code, "step": refused.failure.Step, "state": refused.state, "kind": p.Kind, "credentials_endpoint": credentials})
			return
		}
		refuse(502, "gcode_failed", text)
		return
	}
	s.sends.hub.poke(p.Printer)
	reply.Printer, reply.Kind, reply.Commands = p.Printer, p.Kind, len(lines)
	for i := range reply.Output {
		reply.Output[i] = redact(reply.Output[i], secret)
	}
	writeJSON(w, 200, reply)
}

type gcodeRefusal struct {
	state   CommandState
	failure failure
}

func (e *gcodeRefusal) Error() string { return e.failure.Error }

func ranOut(ctx context.Context, err error) bool {
	return err != nil && errors.Is(ctx.Err(), context.DeadlineExceeded)
}

func (bambuDriver) gcode(ctx context.Context, s *Server, p *PrinterConfig, secret string, lines []string) (*gcodeReply, error) {
	result := s.runBambuCommand(ctx, p, secret, bambuCommand{scope: "print", body: map[string]any{"command": "gcode_line", "param": strings.Join(lines, "\n") + "\n"},
		codes: "control", what: "the G-code", judge: func(_ bambuHeard, accepted bool) (CommandState, string, []any) {
			if accepted {
				return CommandConfirmed, "", nil
			}
			return CommandPending, "", nil
		}})
	if result.State != CommandConfirmed {
		return nil, &gcodeRefusal{result.State, failure{Error: result.Error, Code: result.Code, Step: result.Step}}
	}
	return &gcodeReply{State: CommandConfirmed}, nil
}

type moonrakerLine struct {
	Message string  `json:"message"`
	Time    float64 `json:"time"`
	Type    string  `json:"type"`
}

func moonrakerConsole(ctx context.Context, h *hostSession, base *url.URL) []moonrakerLine {
	var reply struct {
		Result struct {
			Store []moonrakerLine `json:"gcode_store"`
		} `json:"result"`
	}
	u := base.JoinPath("server/gcode_store")
	u.RawQuery = "count=200"
	if _, err := h.call(ctx, "GET", u.String(), nil, &reply); err != nil {
		return nil
	}
	return reply.Result.Store
}

func (moonrakerDriver) gcode(ctx context.Context, _ *Server, p *PrinterConfig, secret string, lines []string) (*gcodeReply, error) {
	h, base, err := httpSession(ctx, p, secret)
	if err != nil {
		return nil, err
	}
	last := 0.0
	for _, line := range moonrakerConsole(ctx, h, base) {
		last = max(last, line.Time)
	}
	body, _ := json.Marshal(map[string]string{"script": strings.Join(lines, "\n")})
	_, err = h.call(ctx, "POST", base.JoinPath("printer/gcode/script").String(), body, nil)
	reply := &gcodeReply{State: CommandConfirmed}
	if ranOut(ctx, err) {
		reply.State, err = CommandRunning, nil
	}
	if err != nil {
		return nil, err
	}
	rctx, cancel := context.WithTimeout(context.WithoutCancel(ctx), 3*time.Second)
	defer cancel()
	for _, line := range moonrakerConsole(rctx, h, base) {
		if line.Time > last && line.Type == "response" {
			reply.Output = append(reply.Output, line.Message)
		}
	}
	return reply, nil
}

func (octoprintDriver) gcode(ctx context.Context, _ *Server, p *PrinterConfig, secret string, lines []string) (*gcodeReply, error) {
	h, base, err := httpSession(ctx, p, secret)
	if err != nil {
		return nil, err
	}
	body, _ := json.Marshal(map[string]any{"commands": lines})
	if _, err := h.call(ctx, "POST", base.JoinPath("api/printer/command").String(), body, nil); err != nil {
		return nil, err
	}
	return &gcodeReply{State: CommandSent}, nil
}

func (duetDriver) gcode(ctx context.Context, _ *Server, p *PrinterConfig, secret string, lines []string) (*gcodeReply, error) {
	h, base, _, err := duetSession(ctx, p, secret)
	if err != nil {
		return nil, err
	}
	defer duetDisconnect(h, base)
	reply := &gcodeReply{State: CommandSent}
	for _, line := range lines {
		if err := duetGcode(ctx, h, base, line); err != nil {
			return nil, err
		}
		text, err := duetReply(ctx, h, base)
		if err != nil {
			return nil, err
		}
		reply.Output = append(reply.Output, text...)
	}
	return reply, nil
}

func duetReply(ctx context.Context, h *hostSession, base *url.URL) ([]string, error) {
	req, err := http.NewRequestWithContext(ctx, "GET", base.JoinPath("/rr_reply").String(), nil)
	if err != nil {
		return nil, err
	}
	resp, err := h.do(req)
	if err != nil {
		return nil, err
	}
	defer resp.Body.Close()
	raw, _ := io.ReadAll(io.LimitReader(resp.Body, 64<<10))
	if resp.StatusCode != 200 {
		return nil, nil
	}
	return outputLines(string(raw)), nil
}

func outputLines(text string) []string {
	out := []string{}
	for _, line := range strings.Split(text, "\n") {
		if line = strings.TrimSpace(line); line != "" {
			out = append(out, line)
		}
	}
	return out
}

func (repetierDriver) gcode(ctx context.Context, _ *Server, p *PrinterConfig, secret string, lines []string) (*gcodeReply, error) {
	h, base, err := httpSession(ctx, p, secret)
	if err != nil {
		return nil, err
	}
	for _, line := range lines {
		data, _ := json.Marshal(map[string]string{"cmd": line})
		u := base.JoinPath("printer/api", p.Slug)
		u.RawQuery = url.Values{"a": {"send"}, "data": {string(data)}}.Encode()
		if _, err := h.call(ctx, "GET", u.String(), nil, nil); err != nil {
			return nil, err
		}
	}
	return &gcodeReply{State: CommandSent}, nil
}

func (flashforgeDriver) gcode(ctx context.Context, _ *Server, p *PrinterConfig, _ string, lines []string) (*gcodeReply, error) {
	c, err := flashforgeDial(ctx, p)
	if err != nil {
		return nil, err
	}
	defer c.close()
	reply := &gcodeReply{State: CommandConfirmed}
	for _, line := range lines {
		left := time.Minute
		if deadline, ok := ctx.Deadline(); ok {
			left = time.Until(deadline)
		}
		text, err := c.command(line, left)
		if ranOut(ctx, err) {
			reply.State = CommandRunning
			return reply, nil
		}
		if err != nil {
			return nil, err
		}
		reply.Output = append(reply.Output, outputLines(text)...)
	}
	return reply, nil
}

func (crealityDriver) gcode(ctx context.Context, _ *Server, p *PrinterConfig, _ string, lines []string) (*gcodeReply, error) {
	for _, line := range lines {
		if err := crealitySet(ctx, p, map[string]any{"gcodeCmd": line}); err != nil {
			return nil, err
		}
	}
	return &gcodeReply{State: CommandSent}, nil
}
