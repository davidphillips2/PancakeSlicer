package main

import (
	"context"
	"encoding/json"
	"io"
	"math"
	"net/http"
	"strconv"
	"time"
)

const maxJobWait = 300

type waitRequest struct {
	For     string `json:"for,omitempty" doc:"slice (default), send (the upload has finished) or print (the printer finished, failed or stopped the print)"`
	Timeout *int   `json:"timeout_s,omitempty" doc:"1 to 300 seconds, default 60"`
}

type jobWait struct {
	ID       string     `json:"id"`
	For      string     `json:"for"`
	Done     bool       `json:"done"`
	TimedOut bool       `json:"timed_out"`
	Waited   float64    `json:"waited_s"`
	Slice    *SliceView `json:"slice"`
	Transfer *Transfer  `json:"transfer,omitempty"`
}

func (h *sendHistory) find(id string) *Transfer {
	if h == nil {
		return nil
	}
	h.mu.Lock()
	defer h.mu.Unlock()
	for i := len(h.list) - 1; i >= 0; i-- {
		if h.list[i].ID == id {
			t := h.list[i]
			return &t
		}
	}
	return nil
}

func (s *Server) latestTransfer(j *Job) *Transfer {
	t := j.transferView()
	if t == nil || t.active() {
		return t
	}
	if stored := s.sends.history.find(t.ID); stored != nil && !stored.active() {
		return stored
	}
	return t
}

func (s *Server) awaitTransfer(ctx context.Context, j *Job, wait time.Duration, ready func(*Transfer) bool) (*Transfer, bool) {
	hub := s.sends.hub
	defer hub.subscribe()()
	ctx, cancel := context.WithTimeout(ctx, wait)
	defer cancel()
	for {
		hub.mu.Lock()
		wake := hub.wake
		hub.mu.Unlock()
		t := s.latestTransfer(j)
		if t == nil || ready(t) {
			return t, t != nil
		}
		select {
		case <-ctx.Done():
			return t, false
		case <-streamsClosing:
			return t, false
		case <-wake:
		}
	}
}

func (s *Server) waitJob(w http.ResponseWriter, r *http.Request) {
	j := s.job(w, r)
	if j == nil {
		return
	}
	in := waitRequest{For: r.URL.Query().Get("for")}
	if n, err := strconv.Atoi(r.URL.Query().Get("timeout")); err == nil {
		in.Timeout = &n
	}
	if r.Method == "POST" {
		raw, err := io.ReadAll(http.MaxBytesReader(w, r.Body, 1<<10))
		if err != nil || len(raw) > 0 && json.Unmarshal(raw, &in) != nil {
			fail(w, 400, "job_wait_target")
			return
		}
	}
	in.For = cmpOr(in.For, "slice")
	seconds := 60
	if in.Timeout != nil {
		seconds = max(1, min(*in.Timeout, maxJobWait))
	}
	_ = http.NewResponseController(w).SetReadDeadline(time.Time{})
	wait, began := time.Duration(seconds)*time.Second, time.Now()
	out := jobWait{ID: j.ID, For: in.For}
	switch in.For {
	case "slice":
		ctx, cancel := context.WithTimeout(r.Context(), wait)
		defer cancel()
		waitForJob(ctx, j)
		out.Done = j.State().Finished()
	case "send", "print":
		if s.latestTransfer(j) == nil {
			fail(w, 404, "job_hasnt_been_sent")
			return
		}
		out.Transfer, out.Done = s.awaitTransfer(r.Context(), j, wait, func(t *Transfer) bool {
			if t.active() {
				return false
			}
			return in.For == "send" || t.JobEnd != "" || t.State != TransferDone || !t.Start
		})
	default:
		fail(w, 400, "job_wait_target")
		return
	}
	view := sliceView(r, j)
	out.Slice, out.TimedOut, out.Waited = &view, !out.Done, math.Round(time.Since(began).Seconds()*10)/10
	writeJSON(w, 200, out)
}
