package main

import (
	"crypto/rand"
	"encoding/hex"
	"encoding/json"
	"fmt"
	"io"
	"net/http"
	"slices"
	"strconv"
	"strings"
	"sync"
	"time"
)

var (
	streamsClosing = make(chan struct{})
	closeStreams   sync.Once
)

func closeLiveStreams() { closeStreams.Do(func() { close(streamsClosing) }) }

const (
	liveRing      = 512
	liveHeartbeat = 4 * time.Second
	liveLinger    = time.Minute
	liveCoalesce  = time.Second
)

type liveEvent struct {
	id         uint64
	kind       string
	key        string
	transition bool
	data       []byte
}

type liveFeed struct {
	server *Server
	epoch  string

	mu      sync.Mutex
	head    uint64
	ring    []liveEvent
	full    []byte
	changed chan struct{}
	viewers int
	stop    chan struct{}
	idle    *time.Timer

	sampling  sync.Mutex
	published statusSnapshot
	started   bool
	sent      map[string]time.Time
}

func newLiveFeed(s *Server) *liveFeed {
	epoch := make([]byte, 6)
	rand.Read(epoch)
	return &liveFeed{server: s, epoch: hex.EncodeToString(epoch), changed: make(chan struct{}), sent: map[string]time.Time{}}
}

func (f *liveFeed) publish(kind, key string, transition bool, value any) {
	data, _ := json.Marshal(value)
	f.mu.Lock()
	defer f.mu.Unlock()
	f.push(kind, key, transition, data)
	f.full, _ = json.Marshal(f.published)
}

func (f *liveFeed) announce(kind, key string, value any) {
	data, _ := json.Marshal(value)
	f.mu.Lock()
	defer f.mu.Unlock()
	f.push(kind, key, true, data)
}

func (f *liveFeed) push(kind, key string, transition bool, data []byte) liveEvent {
	f.head++
	e := liveEvent{f.head, kind, key, transition, data}
	if len(f.ring) == liveRing {
		f.ring = slices.Delete(f.ring, 0, 1)
	}
	f.ring = append(f.ring, e)
	close(f.changed)
	f.changed = make(chan struct{})
	return e
}

func sameJSON(a, b any) bool {
	x, _ := json.Marshal(a)
	y, _ := json.Marshal(b)
	return string(x) == string(y)
}

func (f *liveFeed) ready(key string, now time.Time, wait *time.Duration) bool {
	left := liveCoalesce - now.Sub(f.sent[key])
	if left <= 0 {
		return true
	}
	if *wait == 0 || left < *wait {
		*wait = left
	}
	return false
}

func (f *liveFeed) sample() time.Duration {
	f.sampling.Lock()
	defer f.sampling.Unlock()
	s := f.server
	snap, now, wait := s.snapshot(), time.Now(), time.Duration(0)
	same := f.started && snap.Enabled == f.published.Enabled && snap.Queue == f.published.Queue && sameJSON(snap.Connections, f.published.Connections) &&
		slices.EqualFunc(snap.Status, f.published.Status, func(a, b PrinterStatus) bool { return a.Printer == b.Printer })
	if !same {
		f.started, f.published = true, snap
		f.published.Status = slices.Clone(snap.Status)
		f.publish("connections", "", false, f.published)
	} else {
		for i, st := range snap.Status {
			was := f.published.Status[i]
			if sameJSON(st, was) {
				continue
			}
			transition := st.State != was.State || st.Link != was.Link || st.Online != was.Online || !sameJSON(st.Messages, was.Messages)
			if !transition && !f.ready("status/"+st.Printer, now, &wait) {
				continue
			}
			f.published.Status[i] = st
			f.sent["status/"+st.Printer] = now
			f.publish("status", st.Printer, transition, map[string]any{"status": []PrinterStatus{st}})
		}
		if !sameJSON(snap.Transfers, f.published.Transfers) {
			transition := !slices.EqualFunc(snap.Transfers, f.published.Transfers, func(a, b Transfer) bool {
				return a.ID == b.ID && a.State == b.State && a.Outcome == b.Outcome && a.JobEnd == b.JobEnd
			})
			if transition || f.ready("transfers", now, &wait) {
				f.published.Transfers = snap.Transfers
				f.sent["transfers"] = now
				f.publish("transfers", "", transition, map[string]any{"transfers": snap.Transfers})
			}
		}
	}
	if slices.ContainsFunc(snap.Transfers, func(t Transfer) bool { return t.active() }) && (wait == 0 || wait > 250*time.Millisecond) {
		wait = 250 * time.Millisecond
	}
	return wait
}

func (f *liveFeed) attach() func() {
	f.mu.Lock()
	f.viewers++
	if f.idle != nil {
		f.idle.Stop()
		f.idle = nil
	}
	start := f.stop == nil
	if start {
		f.stop = make(chan struct{})
	}
	stop := f.stop
	f.mu.Unlock()
	if start {
		go f.run(stop)
	}
	return func() {
		f.mu.Lock()
		defer f.mu.Unlock()
		if f.viewers--; f.viewers > 0 {
			return
		}
		var idle *time.Timer
		idle = time.AfterFunc(liveLinger, func() {
			f.mu.Lock()
			defer f.mu.Unlock()
			if f.idle == idle {
				close(f.stop)
				f.stop, f.idle = nil, nil
			}
		})
		f.idle = idle
	}
}

func (f *liveFeed) run(stop chan struct{}) {
	hub := f.server.sends.hub
	for {
		hub.mu.Lock()
		wake := hub.wake
		hub.mu.Unlock()
		var tick <-chan time.Time
		if wait := f.sample(); wait > 0 {
			tick = time.After(wait)
		}
		select {
		case <-stop:
			return
		case <-streamsClosing:
			return
		case <-wake:
		case <-tick:
		}
	}
}

func (f *liveFeed) cursor(id string) (uint64, bool) {
	epoch, n, ok := strings.Cut(id, ".")
	at, err := strconv.ParseUint(n, 10, 64)
	return at, ok && err == nil && epoch == f.epoch
}

func (f *liveFeed) since(after uint64, resume, deltas bool) ([]liveEvent, uint64, <-chan struct{}) {
	f.mu.Lock()
	defer f.mu.Unlock()
	if !resume || after > f.head || len(f.ring) > 0 && after+1 < f.ring[0].id {
		var out []liveEvent
		if f.full != nil {
			out = append(out, liveEvent{id: f.head, kind: "connections", data: f.full})
		}
		return out, f.head, f.changed
	}
	start, _ := slices.BinarySearchFunc(f.ring, after+1, func(e liveEvent, id uint64) int { return int(int64(e.id) - int64(id)) })
	out, seen, replaced := []liveEvent{}, map[string]bool{}, false
	for i := len(f.ring) - 1; i >= start; i-- {
		e := f.ring[i]
		printers := e.kind == "status" || e.kind == "transfers" || e.kind == "connections"
		if printers && !deltas {
			if !replaced {
				out = append(out, liveEvent{id: e.id, kind: "connections", data: f.full})
			}
			replaced = true
			continue
		}
		key := e.kind + "/" + e.key
		if !e.transition && (seen[key] || printers && seen["connections/"]) {
			continue
		}
		seen[key] = true
		out = append(out, e)
	}
	slices.Reverse(out)
	return out, f.head, f.changed
}

func (s *Server) liveEvents(w http.ResponseWriter, r *http.Request) {
	controller := http.NewResponseController(w)
	if _, ok := w.(http.Flusher); !ok {
		fail(w, 500, "live_updates_arent_available")
		return
	}
	defer s.sends.hub.subscribe()()
	defer s.live.attach()()
	w.Header().Set("Content-Type", "text/event-stream")
	w.Header().Set("Cache-Control", "no-cache")
	w.Header().Set("X-Accel-Buffering", "no")
	defer controller.SetWriteDeadline(time.Time{})
	send := func(text string) bool {
		if controller.SetWriteDeadline(time.Now().Add(15*time.Second)) != nil {
			return false
		}
		_, err := io.WriteString(w, text)
		return err == nil && controller.Flush() == nil
	}
	last := r.URL.Query().Get("after")
	if header := r.Header.Get("Last-Event-ID"); header != "" {
		last = header
	}
	after, resume := s.live.cursor(last)
	deltas := r.URL.Query().Get("deltas") == "1"
	if !resume {
		s.live.sample()
	}
	const ping = "event: ping\ndata: {}\n\n"
	if !send("retry: 600000\n\n" + ping) {
		return
	}
	heartbeat := time.NewTimer(liveHeartbeat)
	defer heartbeat.Stop()
	for {
		events, head, changed := s.live.since(after, resume, deltas)
		after, resume = head, true
		if len(events) > 0 {
			var b strings.Builder
			for _, e := range events {
				fmt.Fprintf(&b, "id: %s.%d\nevent: %s\ndata: %s\n\n", s.live.epoch, e.id, e.kind, e.data)
			}
			if !send(b.String()) {
				return
			}
			heartbeat.Reset(liveHeartbeat)
		}
		select {
		case <-r.Context().Done():
			return
		case <-streamsClosing:
			return
		case <-changed:
		case <-heartbeat.C:
			if !send(ping) {
				return
			}
			heartbeat.Reset(liveHeartbeat)
		}
	}
}
