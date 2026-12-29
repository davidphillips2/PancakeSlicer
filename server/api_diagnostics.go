package main

import (
	"bytes"
	"net/http"
	"runtime"
	"slices"
	"strconv"
	"strings"
	"time"
)

type diagnosticPrinter struct {
	Printer string    `json:"printer"`
	Name    string    `json:"name"`
	Kind    string    `json:"kind"`
	Link    LinkState `json:"link,omitempty"`
	State   string    `json:"state"`
	Detail  string    `json:"detail,omitempty"`
}

type diagnostics struct {
	At          time.Time           `json:"at"`
	Status      string              `json:"status" doc:"ok or degraded"`
	Problems    []string            `json:"problems"`
	About       About               `json:"about"`
	UptimeS     int                 `json:"uptime_s"`
	Server      serverInfo          `json:"server"`
	Engine      map[string]any      `json:"engine"`
	Jobs        map[string]int      `json:"jobs"`
	MaxJobs     int                 `json:"max_jobs"`
	MaxQueue    int                 `json:"max_queue"`
	Storage     storageView         `json:"storage"`
	ResultCache any                 `json:"result_cache"`
	Printers    []diagnosticPrinter `json:"printers"`
	PrintQueue  int                 `json:"print_queue"`
	Auth        struct {
		Required bool `json:"required"`
	} `json:"auth"`
	Schemas map[string]int `json:"schemas"`
	Memory  uint64         `json:"server_memory_bytes"`
}

const lowDisk = 1 << 30

func (s *Server) diagnostics(w http.ResponseWriter, r *http.Request) {
	w.Header().Set("Cache-Control", "no-store")
	live := s.cfg.live()
	out := diagnostics{At: time.Now().UTC(), Status: "ok", Problems: []string{}, About: buildAbout(s.cfg), UptimeS: int(time.Since(processStarted).Seconds()), Server: s.serverInfo(),
		Jobs: map[string]int{}, MaxJobs: live.MaxJobs, MaxQueue: live.MaxQueue, Storage: s.storage(), ResultCache: jobResultStats(s.jobs), Printers: []diagnosticPrinter{},
		PrintQueue: len(s.sends.queue.list()), Schemas: map[string]int{"library": schemas.Library, "workspace": schemas.Workspace}}
	out.Auth.Required = s.tokens.required()
	if s.jobs.cfg.NativeHealth != nil {
		out.Engine = s.jobs.cfg.NativeHealth.snapshot(s.cfg.Tool)
		if state, _ := out.Engine["engine_state"].(HealthState); state == HealthDegraded {
			reason, _ := out.Engine["reason"].(string)
			out.Problems = append(out.Problems, "Slicing engine: "+reason)
		}
	}
	for _, j := range s.visibleJobs(r) {
		out.Jobs[string(j.State())]++
	}
	for _, p := range s.sends.connections() {
		st, _ := s.sends.hub.current(p.Printer)
		out.Printers = append(out.Printers, diagnosticPrinter{p.Printer, p.Name, p.Kind, st.Link, cmpOr(st.State, "unwatched"), st.Detail})
		if st.State == "offline" {
			out.Problems = append(out.Problems, p.Name+" is offline: "+st.Detail)
		}
	}
	if out.Storage.Free != nil && *out.Storage.Free < lowDisk {
		out.Problems = append(out.Problems, "Less than 1 GB of disk space is left.")
	}
	if _, err := s.libraryDocument(); err != nil {
		out.Problems = append(out.Problems, "Profile library: "+storageCause(err))
	}
	if len(out.Problems) > 0 {
		out.Status = "degraded"
	}
	var memory runtime.MemStats
	runtime.ReadMemStats(&memory)
	out.Memory = memory.Sys
	writeJSON(w, 200, out)
}

type logLines struct {
	Lines []string `json:"lines"`
	Total int      `json:"total" doc:"Lines that matched, including any beyond the limit"`
}

func (l *logTail) search(text string, n int) logLines {
	out, low := logLines{Lines: []string{}}, strings.ToLower(text)
	for _, line := range bytes.Split(l.last(0), []byte{'\n'}) {
		if len(line) > 0 && strings.Contains(strings.ToLower(string(line)), low) {
			out.Lines = append(out.Lines, string(line))
		}
	}
	out.Total = len(out.Lines)
	if n > 0 && len(out.Lines) > n {
		out.Lines = slices.Clone(out.Lines[len(out.Lines)-n:])
	}
	return out
}

func searchLog(w http.ResponseWriter, r *http.Request) bool {
	q := r.URL.Query()
	text, format := q.Get("search"), q.Get("format")
	if text == "" && format != "json" {
		return false
	}
	n, _ := strconv.Atoi(q.Get("lines"))
	found := serverLog.search(text, n)
	w.Header().Set("Cache-Control", "no-store")
	if format == "json" {
		writeJSON(w, 200, found)
		return true
	}
	w.Header().Set("Content-Type", "text/plain; charset=utf-8")
	for _, line := range found.Lines {
		_, _ = w.Write([]byte(line + "\n"))
	}
	return true
}

type accessView struct {
	Required bool     `json:"required" doc:"Whether this server needs a token"`
	SignedIn bool     `json:"signed_in"`
	Token    string   `json:"token_name,omitempty"`
	Scopes   []string `json:"scopes" doc:"What this request may do. Without tokens on the server that is everything except reading printer credentials remotely"`
}

func (s *Server) getAccess(w http.ResponseWriter, r *http.Request) {
	w.Header().Set("Cache-Control", "no-store")
	out := accessView{Required: s.tokens.required(), Scopes: []string{}}
	if t := s.tokens.identify(r); t != nil {
		out.SignedIn, out.Token = true, t.Name
		for _, scope := range tokenScopes {
			if t.allows(scope) {
				out.Scopes = append(out.Scopes, scope)
			}
		}
	} else if !out.Required {
		out.Scopes = append(out.Scopes, tokenScopes...)
	}
	writeJSON(w, 200, out)
}
