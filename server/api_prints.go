package main

import (
	"errors"
	"io"
	"mime"
	"net/http"
	"os"
	"path/filepath"
	"slices"
	"strconv"
	"time"
)

type archivedPrint struct {
	printSummary
	Output  string        `json:"output"`
	Bytes   int64         `json:"bytes"`
	Created time.Time     `json:"created"`
	Nozzles []printNozzle `json:"nozzles,omitempty"`
	Bed     []float64     `json:"bed,omitempty"`
	Project string        `json:"project,omitempty"`
	Version uint64        `json:"version,omitempty"`
	Queued  bool          `json:"queued"`
	Sends   []Transfer    `json:"sends,omitempty" doc:"Every time this file was sent, newest first"`
}

type archivedPrints struct {
	Prints []archivedPrint `json:"prints"`
	Total  int             `json:"total"`
}

func (a *printArchive) ids() []string {
	if a == nil || a.dir == "" {
		return nil
	}
	entries, _ := os.ReadDir(a.dir)
	out := []string{}
	for _, entry := range entries {
		if entry.IsDir() && jobIDPattern.MatchString(entry.Name()) {
			out = append(out, entry.Name())
		}
	}
	return out
}

func (h *sendHistory) sendsOf(print string) []Transfer {
	if h == nil {
		return nil
	}
	h.mu.Lock()
	defer h.mu.Unlock()
	out := []Transfer{}
	for i := len(h.list) - 1; i >= 0; i-- {
		if h.list[i].Print == print {
			out = append(out, h.list[i])
		}
	}
	return out
}

func (s *Server) archivedPrint(id string) *archivedPrint {
	rec := s.sends.archive.get(id)
	if rec == nil {
		return nil
	}
	sum := s.sends.archive.summary(id)
	return &archivedPrint{printSummary: *sum, Output: rec.Output, Bytes: rec.Bytes, Created: rec.Created, Nozzles: rec.Nozzles, Bed: rec.Bed, Project: rec.Project, Version: rec.Version, Queued: s.sends.queue.prints()[id]}
}

func (s *Server) listPrints(w http.ResponseWriter, r *http.Request) {
	q := r.URL.Query()
	offset, _ := strconv.Atoi(q.Get("offset"))
	limit, err := strconv.Atoi(q.Get("limit"))
	if err != nil || limit <= 0 {
		limit = 100
	}
	all := []archivedPrint{}
	for _, id := range s.sends.archive.ids() {
		p := s.archivedPrint(id)
		if p == nil || q.Get("reprintable") == "1" && !p.Reprintable {
			continue
		}
		if printer := q.Get("printer"); printer != "" {
			if p.Sends = slices.DeleteFunc(s.sends.history.sendsOf(id), func(t Transfer) bool { return t.Printer != printer }); len(p.Sends) == 0 {
				continue
			}
			p.Sends = nil
		}
		all = append(all, *p)
	}
	slices.SortFunc(all, func(a, b archivedPrint) int { return b.Created.Compare(a.Created) })
	from := max(0, min(offset, len(all)))
	writeJSON(w, 200, archivedPrints{Prints: all[from:min(from+limit, len(all))], Total: len(all)})
}

func (s *Server) getPrint(w http.ResponseWriter, r *http.Request) {
	p := s.archivedPrint(r.PathValue("id"))
	if p == nil {
		fail(w, 404, "print_not_archived")
		return
	}
	p.Sends = s.sends.history.sendsOf(p.ID)
	writeJSON(w, 200, p)
}

func (s *Server) downloadPrint(w http.ResponseWriter, r *http.Request) {
	rec := s.sends.archive.get(r.PathValue("id"))
	if rec == nil {
		fail(w, 404, "print_not_archived")
		return
	}
	f, err := openStored(s.sends.archive.file(rec))
	if err != nil {
		fail(w, 410, "sliced_file_has_expired")
		return
	}
	defer f.Close()
	w.Header().Set("Content-Type", "application/octet-stream")
	w.Header().Set("Content-Disposition", mime.FormatMediaType("attachment", map[string]string{"filename": rec.Filename}))
	w.Header().Set("Content-Length", strconv.FormatInt(f.Size(), 10))
	if r.Method != "HEAD" {
		_, _ = io.Copy(w, f)
	}
}

func (a *printArchive) forget(rec *printRecord) error {
	a.mu.Lock()
	defer a.mu.Unlock()
	files, err := filepath.Glob(filepath.Join(a.dir, rec.ID, "print.gcode*"))
	for _, file := range files {
		err = errors.Join(err, os.Remove(file))
	}
	return err
}

func (s *Server) deletePrint(w http.ResponseWriter, r *http.Request) {
	id := r.PathValue("id")
	rec := s.sends.archive.get(id)
	if rec == nil {
		fail(w, 404, "print_not_archived")
		return
	}
	if s.sends.queue.prints()[id] {
		fail(w, 409, "print_still_queued")
		return
	}
	if err := s.sends.archive.forget(rec); err != nil {
		fail(w, 500, "print_queue_storage", storageCause(err))
		return
	}
	audit(map[string]any{"event": "print_forgotten", "print": id, "client": s.clientIP(r)})
	w.WriteHeader(204)
}
