package main

import (
	"bytes"
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"log"
	"net/http"
	"os"
	"path/filepath"
	"sort"
	"strconv"
	"strings"
	"sync"
	"time"
)

type statusHub struct {
	m         *SendManager
	mu        sync.Mutex
	subs      int
	status    map[string]PrinterStatus
	monitors  map[string]*monitor
	wake      chan struct{}
	polled    chan struct{}
	idle      *time.Timer
	keep      bool
	closed    bool
	running   sync.WaitGroup
	listeners map[string]map[chan bambuHeard]struct{}
}

type bambuHeard struct {
	echo   *bambuEcho
	trays  bool
	full   bool
	state  []AMSTray
	status *PrinterStatus
}

type bambuEcho struct {
	Command  string `json:"command"`
	Sequence string `json:"sequence_id"`
	Result   string `json:"result"`
	Reason   string `json:"reason"`
	ErrCode  int    `json:"err_code"`
}

func (e bambuEcho) refused() bool {
	verdict := cmpOr(e.Result, e.Reason)
	return e.ErrCode != 0 || verdict != "" && !strings.EqualFold(verdict, "success")
}

func (h *statusHub) listen(key string) (<-chan bambuHeard, func()) {
	ch := make(chan bambuHeard, 64)
	h.mu.Lock()
	if h.listeners == nil {
		h.listeners = map[string]map[chan bambuHeard]struct{}{}
	}
	if h.listeners[key] == nil {
		h.listeners[key] = map[chan bambuHeard]struct{}{}
	}
	h.listeners[key][ch] = struct{}{}
	h.mu.Unlock()
	return ch, func() {
		h.mu.Lock()
		delete(h.listeners[key], ch)
		h.mu.Unlock()
	}
}

func (h *statusHub) heard(from *monitor, r bambuHeard) {
	h.mu.Lock()
	defer h.mu.Unlock()
	if h.monitors[from.cfg.Printer] != from {
		return
	}
	for ch := range h.listeners[from.cfg.Printer] {
		select {
		case ch <- r:
		default:
			log.Printf("printer %s: a report listener fell behind; it missed a report", from.cfg.Printer)
		}
	}
}

type monitor struct {
	hub      *statusHub
	cfg      *PrinterConfig
	cancel   context.CancelFunc
	poke     chan struct{}
	link     LinkState
	failures int
	noCFS    bool
	idlePoll time.Duration
	pollAt   time.Time
}

func (mon *monitor) nudge() {
	select {
	case mon.poke <- struct{}{}:
	default:
	}
}

type LinkState string

const (
	LinkConnecting LinkState = "connecting"
	LinkOnline     LinkState = "online"
	LinkRetrying   LinkState = "retrying"
	LinkStopped    LinkState = "stopped"
)

var linkTransitions = map[LinkState]map[LinkState]bool{
	LinkConnecting: {LinkOnline: true, LinkRetrying: true, LinkStopped: true},
	LinkOnline:     {LinkRetrying: true, LinkStopped: true},
	LinkRetrying:   {LinkConnecting: true, LinkStopped: true},
	LinkStopped:    {},
}

func (h *statusHub) linkTo(mon *monitor, next LinkState) bool {
	if mon.link == next {
		return true
	}
	if !linkTransitions[mon.link][next] {
		log.Printf("printer %s: illegal link transition %s -> %s", mon.cfg.Printer, mon.link, next)
		return false
	}
	mon.link = next
	return true
}

const (
	pollInterval     = 2 * time.Second
	idlePollInterval = 15 * time.Second
	monitorLinger    = time.Minute
	retryFirst       = 3 * time.Second
	retryWatched     = 30 * time.Second
	retryMost        = 5 * time.Minute
)

func newStatusHub(m *SendManager) *statusHub {
	return &statusHub{m: m, status: map[string]PrinterStatus{}, monitors: map[string]*monitor{}, wake: make(chan struct{}), polled: make(chan struct{})}
}

func (h *statusHub) staleLocked(key string) bool {
	mon := h.monitors[key]
	if mon == nil || mon.pollAt.IsZero() || !h.status[key].Online || time.Since(mon.pollAt) < pollInterval+time.Second {
		return false
	}
	mon.nudge()
	return true
}

func (h *statusHub) heardFrom(mon *monitor, asked time.Time) {
	h.mu.Lock()
	defer h.mu.Unlock()
	mon.pollAt = asked
	close(h.polled)
	h.polled = make(chan struct{})
}

func (h *statusHub) bump() {
	h.mu.Lock()
	close(h.wake)
	h.wake = make(chan struct{})
	h.mu.Unlock()
}

func (h *statusHub) changed() {
	h.bump()
	go h.reconcile()
}

func (h *statusHub) watching() bool { return h.subs > 0 || h.idle != nil }

func (h *statusHub) subscribe() func() {
	release, _ := h.attach()
	return release
}

func (h *statusHub) attach() (func(), bool) {
	h.mu.Lock()
	woken := !h.watching()
	h.subs++
	if h.idle != nil {
		h.idle.Stop()
		h.idle = nil
	}
	if woken {
		for _, mon := range h.monitors {
			mon.nudge()
		}
	}
	h.mu.Unlock()
	h.reconcile()
	return func() {
		h.mu.Lock()
		defer h.mu.Unlock()
		if h.subs--; h.subs == 0 && !h.closed {
			var idle *time.Timer
			idle = time.AfterFunc(monitorLinger, func() {
				h.mu.Lock()
				if h.idle != idle {
					h.mu.Unlock()
					return
				}
				h.idle = nil
				h.mu.Unlock()
				h.reconcile()
			})
			h.idle = idle
		}
	}, woken
}

func (h *statusHub) close() {
	h.mu.Lock()
	h.closed = true
	if h.idle != nil {
		h.idle.Stop()
		h.idle = nil
	}
	h.mu.Unlock()
	h.reconcile()
}

func (h *statusHub) reconcile() {
	h.m.mu.Lock()
	defer h.m.mu.Unlock()
	h.mu.Lock()
	defer h.mu.Unlock()
	conns := h.m.conns
	h.keep = h.m.keeps(func(c *Config) bool { return c.BackgroundPrinters })
	running := h.m.history.running()
	want := map[string]*PrinterConfig{}
	if !h.closed {
		for _, p := range conns {
			if p.Printer != "" && !p.capabilities().external && (h.keep || h.watching() || running[p.Printer]) {
				want[p.Printer] = p
			}
		}
	}
	for key, mon := range h.monitors {
		if want[key] != mon.cfg {
			h.linkTo(mon, LinkStopped)
			mon.cancel()
			delete(h.monitors, key)
			delete(h.status, key)
		}
	}
	for key, p := range want {
		if h.monitors[key] == nil {
			ctx, cancel := context.WithCancel(context.Background())
			mon := &monitor{hub: h, cfg: p, cancel: cancel, poke: make(chan struct{}, 1), link: LinkConnecting}
			h.monitors[key] = mon
			h.status[key] = PrinterStatus{Printer: key, Link: LinkConnecting, State: "connecting", At: time.Now().UTC()}
			h.running.Add(1)
			go h.run(ctx, mon)
		}
	}
	if !h.closed && h.keep && h.m.keeps(func(c *Config) bool { return c.WarmCameras }) {
		h.m.cameras.keep(want)
	} else {
		h.m.cameras.keep(nil)
	}
	close(h.wake)
	h.wake = make(chan struct{})
}

func (h *statusHub) set(from *monitor, st PrinterStatus) {
	key := from.cfg.Printer
	st.Printer = key
	h.mu.Lock()
	prev, ok := h.status[key]
	if h.monitors[key] != from {
		h.mu.Unlock()
		return
	}
	if st.Online {
		h.linkTo(from, LinkOnline)
	}
	st.Link = from.link
	prev.At, st.At = time.Time{}, time.Time{}
	a, _ := json.Marshal(prev)
	b, _ := json.Marshal(st)
	st.At = time.Now().UTC()
	if ok && bytes.Equal(a, b) {
		h.mu.Unlock()
		return
	}
	h.status[key] = st
	close(h.wake)
	h.wake = make(chan struct{})
	h.mu.Unlock()
	if h.m.history.confirmStarted(st) || h.m.history.recordEnd(st) {
		h.changed()
	}
}

func (h *statusHub) current(key string) (PrinterStatus, bool) {
	h.mu.Lock()
	defer h.mu.Unlock()
	st, ok := h.status[key]
	return st, ok
}

func (h *statusHub) awaitOnline(ctx context.Context, key string) bool {
	for {
		h.mu.Lock()
		online, wake := h.status[key].Online, h.wake
		h.mu.Unlock()
		if ctx.Err() != nil {
			return false
		}
		if online {
			return true
		}
		select {
		case <-ctx.Done():
			return false
		case <-wake:
		}
	}
}

func (h *statusHub) watched(ctx context.Context, key string, limit time.Duration, ready func(PrinterStatus) bool) (PrinterStatus, bool) {
	release, woken := h.attach()
	defer release()
	deadline := time.NewTimer(limit)
	defer deadline.Stop()
	h.mu.Lock()
	first, failures := h.monitors[key], 0
	if first != nil {
		failures = first.failures
	}
	h.mu.Unlock()
	for {
		h.mu.Lock()
		st, ok := h.status[key]
		wake, polled := h.wake, h.polled
		mon := h.monitors[key]
		stale := h.staleLocked(key)
		retrying := woken && mon != nil && mon == first && failures > 0 && !st.Online && mon.failures == failures
		h.mu.Unlock()
		if ok && !retrying && !stale && ready(st) {
			return st, ok
		}
		select {
		case <-wake:
		case <-polled:
		case <-deadline.C:
			return st, ok
		case <-ctx.Done():
			return st, ok
		}
	}
}

func (h *statusHub) poke(key string) {
	h.mu.Lock()
	defer h.mu.Unlock()
	if mon := h.monitors[key]; mon != nil {
		mon.nudge()
	}
}

func (h *statusHub) run(ctx context.Context, mon *monitor) {
	defer h.running.Done()
	p := mon.cfg
	retry := backoff{first: retryFirst, most: retryMost}
	for ctx.Err() == nil {
		secret, err := p.secret()
		began := time.Now()
		if err == nil {
			err = p.driver().status(ctx, mon, secret)
		}
		if ctx.Err() != nil {
			return
		}
		h.mu.Lock()
		h.linkTo(mon, LinkRetrying)
		mon.failures++
		limit := retryMost
		if h.watching() {
			limit = retryWatched
		}
		h.mu.Unlock()
		h.set(mon, PrinterStatus{State: "offline", Detail: redact(fmt.Sprint(err), secret)})
		h.bump()
		if time.Since(began) > time.Minute {
			retry.reset()
		}
		if rest(ctx, retry.next(limit), mon.poke) {
			retry.reset()
		}
		h.mu.Lock()
		moved := h.monitors[p.Printer] == mon && h.linkTo(mon, LinkConnecting) && !h.keep
		h.mu.Unlock()
		if moved {
			h.set(mon, PrinterStatus{State: "connecting"})
		}
	}
}

func (mon *monitor) publish(st PrinterStatus) { mon.hub.set(mon, st) }

func (mon *monitor) interval() time.Duration {
	mon.hub.mu.Lock()
	defer mon.hub.mu.Unlock()
	switch {
	case mon.hub.watching():
		return pollInterval
	case mon.idlePoll > 0:
		return mon.idlePoll
	}
	return idlePollInterval
}

func (mon *monitor) poll(ctx context.Context, timeout time.Duration, next func(context.Context) (PrinterStatus, error)) error {
	for {
		asked := time.Now()
		rctx, cancel := context.WithTimeout(ctx, timeout)
		st, err := next(rctx)
		cancel()
		if err != nil {
			return err
		}
		mon.publish(st)
		mon.hub.heardFrom(mon, asked)
		if rest(ctx, mon.interval(), mon.poke); ctx.Err() != nil {
			return ctx.Err()
		}
	}
}

type statusSnapshot struct {
	Enabled     bool             `json:"enabled"`
	Connections []ConnectionView `json:"connections"`
	Status      []PrinterStatus  `json:"status"`
	Transfers   []Transfer       `json:"transfers"`
	Queue       uint64           `json:"queue"`
}

func (s *Server) snapshot() statusSnapshot {
	m := s.sends
	snap := statusSnapshot{Enabled: m.enabled(), Connections: []ConnectionView{}, Status: []PrinterStatus{}, Transfers: m.activeTransfers(), Queue: m.queue.current()}
	for _, p := range m.connections() {
		view := p.view()
		view.Cameras = m.cameras.known(p)
		snap.Connections = append(snap.Connections, view)
	}
	m.hub.mu.Lock()
	for _, st := range m.hub.status {
		snap.Status = append(snap.Status, st)
	}
	m.hub.mu.Unlock()
	for i := range snap.Status {
		snap.Status[i] = s.withJob(snap.Status[i])
	}
	sort.Slice(snap.Status, func(i, j int) bool { return snap.Status[i].Printer < snap.Status[j].Printer })
	active := map[string]bool{}
	for _, t := range snap.Transfers {
		active[t.ID] = true
	}
	for _, t := range m.history.recent(2 * time.Minute) {
		if !active[t.ID] {
			snap.Transfers = append(snap.Transfers, t)
		}
	}
	return snap
}

type sendHistory struct {
	path string
	mu   sync.Mutex
	list []Transfer
}

const sendHistoryCap = 5000

const jobEndStale = 5 * time.Second

func backupOnce(path string, b []byte) error {
	if _, err := os.Stat(path); !errors.Is(err, os.ErrNotExist) {
		return err
	}
	return writeFileAtomic(path, b)
}

func loadSendHistory(dir string) *sendHistory {
	h := &sendHistory{path: filepath.Join(dir, "sends.json")}
	b, err := os.ReadFile(h.path)
	if err != nil {
		if !errors.Is(err, os.ErrNotExist) {
			logWarn("send history %s: %v", h.path, err)
		}
		return h
	}
	var file struct {
		Sends []Transfer `json:"sends"`
	}
	if err := json.Unmarshal(b, &file); err != nil {
		logWarn("send history %s is not valid JSON; kept as %s.invalid", h.path, h.path)
		os.Rename(h.path, h.path+".invalid")
		return h
	}
	h.list = file.Sends
	now := time.Now().UTC()
	migrated, renamed := 0, 0
	for i := range h.list {
		t := &h.list[i]
		if t.active() {
			t.Error, t.Finished = "The service restarted during this transfer; check the printer before sending again", &now
			t.Outcome, t.Reason, t.Recovery = "failed", "interrupted", "Check the printer's screen before sending again."
			t.to(TransferFailed)
		}
		if t.Outcome == "waiting_for_printer" {
			t.Outcome = "unconfirmed"
			renamed++
		}
		if t.Outcome == "" {
			t.Outcome = recordedOutcome(*t)
			if t.Outcome == "failed" {
				t.Reason = "unknown"
			}
			migrated++
		}
	}
	stale, ran := 0, 0
	for i := range h.list {
		t := &h.list[i]
		if t.JobEnd == "" || t.Running || t.JobEndAt == nil {
			continue
		}
		if t.Finished != nil && t.JobEndAt.Sub(*t.Finished) < jobEndStale {
			log.Printf("send history: cleared %s of %s on %s (%s): reported %s after the send, before the job ran", t.JobEnd, t.Filename, t.Name, t.ID, t.JobEndAt.Sub(*t.Finished).Round(time.Second))
			t.JobEnd, t.JobEndAt = "", nil
			stale++
		} else {
			t.Running = true
		}
		ran++
	}
	if stale > 0 {
		log.Printf("send history: cleared %d job ends reported before their job ran", stale)
	}
	if ran > 0 {
		if err := backupOnce(h.path+".pre-running", b); err != nil {
			logWarn("send history: cannot back up %s before migrating it: %v", h.path, err)
			return h
		}
		if migrated == 0 {
			h.writeLocked()
		}
	}
	if renamed > 0 {
		if err := backupOnce(h.path+".pre-unconfirmed", b); err != nil {
			log.Printf("warning: send history: cannot back up %s before migrating it: %v", h.path, err)
			return h
		}
		if migrated == 0 {
			h.writeLocked()
		}
		log.Printf("send history: renamed the outcome of %d unconfirmed sends from waiting_for_printer", renamed)
	}
	if migrated > 0 {
		backup := h.path + ".pre-outcome"
		if _, err := os.Stat(backup); errors.Is(err, os.ErrNotExist) {
			if err := writeFileAtomic(backup, b); err != nil {
				logWarn("send history: cannot back up %s before migrating it: %v", h.path, err)
				return h
			}
		}
		h.writeLocked()
		log.Printf("send history: recorded the outcome of %d earlier sends (backup %s)", migrated, backup)
	}
	return h
}

func recordedOutcome(t Transfer) string {
	switch {
	case t.State != TransferDone:
		return "failed"
	case !t.Start:
		return "uploaded"
	case strings.Contains(t.Message, "did not confirm"):
		return "unconfirmed"
	}
	return "printing"
}

func (h *sendHistory) record(t Transfer) {
	if h == nil {
		return
	}
	t.sent, t.cancel = nil, nil
	h.mu.Lock()
	defer h.mu.Unlock()
	replaced := false
	for i := range h.list {
		if h.list[i].ID == t.ID {
			h.list[i], replaced = t, true
		}
	}
	if !replaced {
		h.list = append(h.list, t)
	}
	if len(h.list) > sendHistoryCap {
		h.list = h.list[len(h.list)-sendHistoryCap:]
	}
	h.writeLocked()
}

func (h *sendHistory) writeLocked() {
	b, _ := json.MarshalIndent(struct {
		Sends []Transfer `json:"sends"`
	}{h.list}, "", " ")
	if err := writeFileAtomic(h.path, b); err != nil {
		logWarn("cannot save the send history: %v", err)
	}
}

func sendStem(name string) string {
	return strings.ReplaceAll(strings.TrimSuffix(strings.TrimSuffix(filepath.Base(name), ".3mf"), ".gcode"), " ", "_")
}

func (h *sendHistory) confirmStarted(st PrinterStatus) bool {
	if h == nil || !st.Online || (st.State != "printing" && st.State != "busy" && st.State != "paused") || st.File == "" {
		return false
	}
	h.mu.Lock()
	defer h.mu.Unlock()
	for i := len(h.list) - 1; i >= 0; i-- {
		t := &h.list[i]
		if t.Printer != st.Printer || !t.Start {
			continue
		}
		if t.Outcome != "unconfirmed" || st.At.Before(t.Started) || sendStem(t.Filename) != sendStem(st.File) {
			return false
		}
		t.Outcome, t.Message = "printing", "Printing started; confirmed by the printer."
		h.writeLocked()
		return true
	}
	return false
}

func (h *sendHistory) recordEnd(st PrinterStatus) bool {
	end := map[string]string{"finished": "finished", "failed": "failed"}[st.State]
	if st.State == "idle" && st.Detail == "cancelled" {
		end = "cancelled"
	}
	running := st.State == "printing" || st.State == "paused" || st.State == "busy"
	if h == nil || !st.Online || end == "" && !running || running && st.File == "" {
		return false
	}
	h.mu.Lock()
	defer h.mu.Unlock()
	for i := len(h.list) - 1; i >= 0; i-- {
		t := &h.list[i]
		if t.Printer != st.Printer || !t.Start {
			continue
		}
		if t.Outcome != "printing" || t.JobEnd != "" || st.At.Before(t.Started) || st.File != "" && sendStem(t.Filename) != sendStem(st.File) {
			return false
		}
		if st.Layer != nil && *st.Layer > 0 && (st.State == "printing" || st.State == "paused") {
			t.Layer = *st.Layer
		}
		if running || !t.Running {
			changed := running && !t.Running
			t.Running = t.Running || running
			if changed {
				h.writeLocked()
			}
			return changed
		}
		t.JobEnd = end
		at := st.At
		t.JobEndAt = &at
		if end == "failed" {
			t.JobErrors = st.Messages
		}
		h.writeLocked()
		return true
	}
	return false
}

func (h *sendHistory) cards() map[string]string {
	out := map[string]string{}
	h.mu.Lock()
	defer h.mu.Unlock()
	for _, t := range h.list {
		key := t.Printer + "\x00" + t.Filename
		switch {
		case !kindCapabilities(t.Kind).keepsCard || t.Printer == "":
		case t.State == "done":
			out[key] = cmpOr(t.Print, t.Job)
		case t.Sent > 0 || t.State == "uploading" || t.State == "starting":
			delete(out, key)
		}
	}
	return out
}

const runningWindow = 7 * 24 * time.Hour
const startingWindow = 2 * time.Minute

func (h *sendHistory) running() map[string]bool {
	out := map[string]bool{}
	if h == nil {
		return out
	}
	h.mu.Lock()
	defer h.mu.Unlock()
	seen := map[string]bool{}
	for i := len(h.list) - 1; i >= 0; i-- {
		t := h.list[i]
		if seen[t.Printer] || !t.Start {
			continue
		}
		seen[t.Printer] = true
		if (t.Outcome == "printing" || t.Outcome == "unconfirmed") && t.JobEnd == "" && time.Since(t.Started) < runningWindow {
			out[t.Printer] = true
		}
	}
	return out
}

func (h *sendHistory) starting(printer string) bool {
	if h == nil {
		return false
	}
	h.mu.Lock()
	defer h.mu.Unlock()
	for i := len(h.list) - 1; i >= 0; i-- {
		if t := h.list[i]; t.Printer == printer && t.Start {
			return (t.Outcome == "printing" || t.Outcome == "unconfirmed") && !t.Running && t.JobEnd == "" && t.Finished != nil && time.Since(*t.Finished) < startingWindow
		}
	}
	return false
}

func (h *sendHistory) prints() map[string]bool {
	out := map[string]bool{}
	if h == nil {
		return out
	}
	h.mu.Lock()
	defer h.mu.Unlock()
	for _, t := range h.list {
		if t.Print != "" {
			out[t.Print] = true
		}
	}
	return out
}

func (h *sendHistory) recent(age time.Duration) []Transfer {
	if h == nil {
		return nil
	}
	h.mu.Lock()
	defer h.mu.Unlock()
	out := []Transfer{}
	latest := map[string]string{}
	for _, t := range h.list {
		latest[t.Printer] = t.ID
	}
	for _, t := range h.list {
		if t.Finished != nil && (time.Since(*t.Finished) < age || latest[t.Printer] == t.ID && (t.Outcome == "unconfirmed" || t.Outcome == "printing")) {
			out = append(out, t)
		}
	}
	return out
}

type sendView struct {
	Transfer
	Summary *printSummary `json:"summary,omitempty"`
}

func (s *Server) listSends(w http.ResponseWriter, r *http.Request) {
	h := s.sends.history
	out := []Transfer{}
	q := r.URL.Query()
	offset, _ := strconv.Atoi(q.Get("offset"))
	limit, err := strconv.Atoi(q.Get("limit"))
	if err != nil || limit <= 0 {
		limit = sendHistoryCap
	}
	total := 0
	if h != nil {
		h.mu.Lock()
		for i := len(h.list) - 1; i >= 0; i-- {
			if key := q.Get("printer"); key == "" || h.list[i].Printer == key {
				if total >= offset && len(out) < limit {
					out = append(out, h.list[i])
				}
				total++
			}
		}
		h.mu.Unlock()
	}
	views := make([]sendView, len(out))
	for i, t := range out {
		views[i] = sendView{Transfer: t, Summary: s.sends.archive.summary(t.Print)}
	}
	writeJSON(w, 200, map[string]any{"sends": views, "total": total})
}
