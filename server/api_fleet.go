package main

import (
	"context"
	"math"
	"net/http"
	"strconv"
	"sync"
	"time"
)

type fleetTray struct {
	Slot      string `json:"slot"`
	Label     string `json:"label"`
	Type      string `json:"type"`
	Color     string `json:"color"`
	Name      string `json:"name,omitempty"`
	Remaining *int   `json:"remaining_pct,omitempty"`
	GramsLeft *int   `json:"grams_left,omitempty" doc:"Only for spools with a tag"`
	Active    bool   `json:"active,omitempty"`
	Extruder  *int   `json:"extruder,omitempty"`
}

type fleetPrinter struct {
	Printer         string           `json:"printer"`
	Name            string           `json:"name"`
	Kind            string           `json:"kind"`
	Model           string           `json:"model,omitempty"`
	Online          bool             `json:"online"`
	Link            LinkState        `json:"link,omitempty"`
	State           string           `json:"state"`
	Detail          string           `json:"detail,omitempty"`
	Ready           bool             `json:"ready" doc:"Online, idle and showing no error, so a print can start once the bed is clear"`
	NotReady        string           `json:"not_ready_because,omitempty"`
	BedMayBeFull    bool             `json:"bed_may_be_occupied,omitempty" doc:"The last print finished or failed and nobody has started another"`
	Attention       []PrinterMessage `json:"attention"`
	Nozzle          *Temp            `json:"nozzle,omitempty"`
	NozzleTemps     []NozzleTemp     `json:"nozzle_temps,omitempty"`
	Bed             *Temp            `json:"bed,omitempty"`
	Chamber         *Temp            `json:"chamber,omitempty"`
	File            string           `json:"file,omitempty"`
	ProgressPct     *float64         `json:"progress_pct,omitempty"`
	Remaining       *int             `json:"remaining_s,omitempty"`
	ETA             *time.Time       `json:"eta,omitempty"`
	Layer           *int             `json:"layer,omitempty"`
	Layers          *int             `json:"layers,omitempty"`
	Job             *deviceJob       `json:"job,omitempty"`
	Transfer        *Transfer        `json:"transfer,omitempty"`
	ReportsFilament bool             `json:"reports_filament"`
	Trays           []fleetTray      `json:"trays"`
	AMS             []AMSUnit        `json:"ams_units,omitempty"`
	Queued          int              `json:"queued" doc:"Queued prints assigned to this printer"`
	NextQueued      string           `json:"next_queued,omitempty" doc:"Queue item this printer could start next"`
	RawGcode        bool             `json:"raw_gcode"`
	At              time.Time        `json:"at"`
}

type fleetQueued struct {
	ID       string    `json:"id"`
	Print    string    `json:"print"`
	Printer  string    `json:"printer,omitempty"`
	Filename string    `json:"filename"`
	TimeS    float64   `json:"time_s,omitempty"`
	Added    time.Time `json:"added"`
	Sending  bool      `json:"sending,omitempty"`
	Error    string    `json:"error,omitempty"`
}

type fleetSlice struct {
	ID       string    `json:"id"`
	State    JobState  `json:"state"`
	Stage    string    `json:"stage,omitempty"`
	Progress *float64  `json:"progress_pct,omitempty"`
	ETA      *float64  `json:"eta_s,omitempty"`
	Position int       `json:"queue_position,omitempty"`
	Filename string    `json:"filename,omitempty"`
	Created  time.Time `json:"created"`
}

type fleetCounts struct {
	Printers  int `json:"printers"`
	Online    int `json:"online"`
	Ready     int `json:"ready"`
	Printing  int `json:"printing"`
	Paused    int `json:"paused"`
	Offline   int `json:"offline"`
	Attention int `json:"needs_attention"`
}

type fleetSummary struct {
	At       time.Time      `json:"at"`
	Enabled  bool           `json:"enabled" doc:"Whether this server may talk to printers"`
	Settled  bool           `json:"settled" doc:"False when a printer hadn't answered yet when the wait ended"`
	Counts   fleetCounts    `json:"counts"`
	Printers []fleetPrinter `json:"printers"`
	Queue    struct {
		Total      int           `json:"total"`
		Unassigned int           `json:"unassigned"`
		Items      []fleetQueued `json:"items"`
	} `json:"queue"`
	Slices struct {
		Queued  int          `json:"queued"`
		Running int          `json:"running"`
		Active  []fleetSlice `json:"active"`
	} `json:"slices"`
	Transfers []Transfer `json:"transfers"`
}

const fleetWait, fleetMaxWait = 5, 15

func (s *Server) settleStatus(ctx context.Context, wait time.Duration) (map[string]PrinterStatus, bool) {
	hub, want := s.sends.hub, map[string]bool{}
	for _, p := range s.sends.connections() {
		if p.Printer != "" && !p.capabilities().external {
			want[p.Printer] = true
		}
	}
	ctx, cancel := context.WithTimeout(ctx, wait)
	defer cancel()
	for {
		out, settled := map[string]PrinterStatus{}, true
		hub.mu.Lock()
		wake, polled := hub.wake, hub.polled
		for key := range want {
			st, ok := hub.status[key]
			if ok {
				out[key] = st
			}
			stale := hub.staleLocked(key)
			settled = settled && ok && !stale && st.State != "connecting"
		}
		hub.mu.Unlock()
		if settled {
			return out, true
		}
		select {
		case <-ctx.Done():
			return out, false
		case <-wake:
		case <-polled:
		}
	}
}

func notReady(state string, st PrinterStatus) string {
	switch state {
	case "sending":
		return "receiving a file"
	case "starting":
		return "starting a print"
	case "connecting", "offline", "printing", "paused", "busy":
		return state
	}
	if st.ErrorCode != 0 {
		return "showing an error"
	}
	return ""
}

func (s *Server) fleetTrays(ctx context.Context, p *PrinterConfig, st PrinterStatus) ([]fleetTray, bool) {
	out := []fleetTray{}
	if !p.capabilities().ams {
		slots, reports := s.readFeed(ctx, p, st)
		for _, slot := range slots {
			out = append(out, fleetTray{Slot: slot.Key, Label: slot.Label, Type: slot.Type, Color: slot.Color})
		}
		return out, reports
	}
	slots, reports := s.readFeed(ctx, p, st)
	for i, t := range st.Trays {
		out = append(out, fleetTray{Slot: slots[i].Key, Label: slots[i].Label, Type: t.Type, Color: t.Color, Name: t.Name, Remaining: t.Remaining, GramsLeft: t.GramsLeft, Active: t.Active, Extruder: t.Extruder})
	}
	return out, reports
}

func (s *Server) fleetPrinter(ctx context.Context, p *PrinterConfig, st PrinterStatus, known bool) fleetPrinter {
	_, raw := p.driver().(gcodeDriver)
	out := fleetPrinter{Printer: p.Printer, Name: p.Name, Kind: p.Kind, Model: p.model, RawGcode: raw, Attention: []PrinterMessage{}, Trays: []fleetTray{}, At: st.At}
	if p.capabilities().external {
		out.State, out.NotReady = "external", "opens files on a computer instead of over the network"
		return out
	}
	state, idle := s.sends.readiness(p, st, known)
	out.Online, out.Link, out.State, out.Detail = st.Online, st.Link, state, st.Detail
	out.NotReady = notReady(state, st)
	out.Ready = idle && out.NotReady == ""
	out.BedMayBeFull = st.State == "finished" || st.State == "failed"
	out.Attention = append(out.Attention, st.Messages...)
	out.Nozzle, out.NozzleTemps, out.Bed, out.Chamber = st.Nozzle, st.NozzleTemps, st.Bed, st.Chamber
	out.File, out.Remaining, out.Layer, out.Layers, out.AMS = st.File, st.Remaining, st.Layer, st.Layers, st.AMS
	if st.Progress != nil {
		out.ProgressPct = ptr(math.Round(*st.Progress*1000) / 10)
	}
	if st.Remaining != nil && st.inPrint() {
		out.ETA = ptr(time.Now().UTC().Add(time.Duration(*st.Remaining) * time.Second).Truncate(time.Second))
	}
	out.Job = s.deviceJob(st)
	out.Trays, out.ReportsFilament = s.fleetTrays(ctx, p, st)
	return out
}

func waitSeconds(r *http.Request, standard, most int) time.Duration {
	n, err := strconv.Atoi(r.URL.Query().Get("wait"))
	if err != nil {
		n = standard
	}
	return time.Duration(max(0, min(n, most))) * time.Second
}

func (s *Server) fleetSummary(w http.ResponseWriter, r *http.Request) {
	w.Header().Set("Cache-Control", "no-store")
	defer s.sends.hub.subscribe()()
	statuses, settled := s.settleStatus(r.Context(), waitSeconds(r, fleetWait, fleetMaxWait))
	conns := []*PrinterConfig{}
	for _, p := range s.sends.connections() {
		if p.Printer != "" {
			conns = append(conns, p)
		}
	}
	out := fleetSummary{Enabled: s.sends.enabled(), Settled: settled, Printers: make([]fleetPrinter, len(conns)), Transfers: s.sends.activeTransfers()}
	var wg sync.WaitGroup
	for i, p := range conns {
		wg.Add(1)
		go func() {
			defer wg.Done()
			st, known := statuses[p.Printer]
			out.Printers[i] = s.fleetPrinter(r.Context(), p, st, known)
		}()
	}
	queue, err := s.queueView(r.Context())
	wg.Wait()
	if err != nil {
		libraryFailure(w, 503, "library_unavailable", "Profiles could not be read.", "retry_storage", 0)
		return
	}
	assigned := map[string]int{}
	out.Queue.Total, out.Queue.Items = len(queue.Items), []fleetQueued{}
	for _, item := range queue.Items {
		assigned[item.Printer]++
		row := fleetQueued{ID: item.ID, Print: item.Print, Printer: item.Printer, Filename: item.Filename, Added: item.Added, Sending: item.Transfer != "", Error: item.Error}
		if item.Summary != nil {
			row.TimeS = item.Summary.TimeS
		}
		out.Queue.Items = append(out.Queue.Items, row)
	}
	out.Queue.Unassigned = assigned[""]
	out.Counts.Printers = len(out.Printers)
	for i := range out.Printers {
		p := &out.Printers[i]
		p.Queued, p.NextQueued = assigned[p.Printer], queue.Next[p.Printer]
		for k := range out.Transfers {
			if out.Transfers[k].Printer == p.Printer {
				p.Transfer = &out.Transfers[k]
			}
		}
		count := func(yes bool, into *int) {
			if yes {
				*into++
			}
		}
		count(p.Online, &out.Counts.Online)
		count(p.Ready, &out.Counts.Ready)
		count(p.State == "printing", &out.Counts.Printing)
		count(p.State == "paused", &out.Counts.Paused)
		count(p.State == "offline", &out.Counts.Offline)
		count(len(p.Attention) > 0 || p.State == "failed", &out.Counts.Attention)
	}
	out.Slices.Queued, out.Slices.Running = s.jobs.Counts()
	out.Slices.Active = []fleetSlice{}
	for _, j := range s.visibleJobs(r) {
		if v := j.View(); !v.LifecycleState.Finished() {
			out.Slices.Active = append(out.Slices.Active, fleetSlice{ID: j.ID, State: v.LifecycleState, Stage: v.Stage, Progress: v.Progress, ETA: v.ETA, Position: v.QueuePosition, Filename: v.Filename, Created: v.Created})
		}
	}
	out.At = time.Now().UTC()
	writeJSON(w, 200, out)
}

type connectionDetail struct {
	ConnectionView
	RawGcode    bool           `json:"raw_gcode"`
	Status      *PrinterStatus `json:"status,omitempty"`
	Queued      int            `json:"queued"`
	Credentials string         `json:"credentials_endpoint" doc:"Admin only"`
}

func (s *Server) getConnection(w http.ResponseWriter, r *http.Request) {
	if !s.sends.enabled() {
		fail(w, 403, "printer_network_connections_disabled")
		return
	}
	key := r.PathValue("printer")
	p := s.sends.connectionFor(key)
	if p == nil {
		s.noPrinter(w, key, "printer_doesnt_have_network")
		return
	}
	_, raw := p.driver().(gcodeDriver)
	out := connectionDetail{ConnectionView: p.view(), RawGcode: raw, Credentials: apiLink(w, r, "printer-connections", key, "credentials")}
	out.Cameras = s.sends.cameras.known(p)
	if p.Printer != "" && !p.capabilities().external {
		st, ok := s.sends.hub.watched(r.Context(), p.Printer, waitSeconds(r, fleetWait, fleetMaxWait), func(st PrinterStatus) bool { return st.State != "connecting" })
		if ok {
			st = s.withJob(st)
			out.Status = &st
		}
		for _, item := range s.sends.queue.list() {
			if item.Printer == p.Printer {
				out.Queued++
			}
		}
	}
	writeJSON(w, 200, out)
}
