package main

import (
	"errors"
	"io/fs"
	"net/http"
	"os"
	"path/filepath"
	"strings"
	"sync"
	"time"
)

type storageItem struct {
	ID    string `json:"id"`
	Bytes int64  `json:"bytes"`
	Cache bool   `json:"cache,omitempty"`
}

type storageView struct {
	Items []storageItem `json:"items"`
	Jobs  int           `json:"jobs"`
	Free  *int64        `json:"free,omitempty"`
	Total *int64        `json:"total,omitempty"`
}

type storageMeter struct {
	mu   sync.Mutex
	at   time.Time
	last storageView
}

const storageFresh = 3 * time.Second
const uploadGrace = 10 * time.Minute

func (s *Server) storageItems() []storageItem {
	data, jobs := s.cfg.DataDir, s.cfg.JobRoot
	named := map[string]*storageItem{}
	order := []string{"projects", "library", "jobs", "stage_cache", "result_cache", "preview_cache", "uploads"}
	for _, id := range order {
		named[id] = &storageItem{ID: id, Cache: strings.HasSuffix(id, "_cache") || id == "uploads"}
	}
	seen := map[[2]uint64]bool{}
	add := func(id, root string, skip ...string) {
		filepath.WalkDir(root, func(path string, d fs.DirEntry, err error) error {
			if err != nil {
				return nil
			}
			if d.IsDir() {
				for _, dir := range skip {
					if path == dir {
						return filepath.SkipDir
					}
				}
				return nil
			}
			info, err := d.Info()
			if err != nil || !info.Mode().IsRegular() {
				return nil
			}
			if key, linked := linkedFile(info); linked {
				if seen[key] {
					return nil
				}
				seen[key] = true
			}
			named[id].Bytes += info.Size()
			return nil
		})
	}
	workspace, blobs := filepath.Join(data, "workspace"), filepath.Join(data, "blobs")
	add("projects", workspace)
	add("library", data, workspace, blobs, jobs)
	entries, _ := os.ReadDir(jobs)
	for _, e := range entries {
		id := map[string]string{"stage-cache": "stage_cache", "result-cache": "result_cache", "patch-preview-cache": "preview_cache", "top-surfaces-cache": "preview_cache"}[e.Name()]
		if id == "" && jobIDPattern.MatchString(e.Name()) {
			id = "jobs"
		}
		if id != "" {
			add(id, filepath.Join(jobs, e.Name()))
		}
	}
	add("uploads", blobs)
	items := make([]storageItem, len(order))
	for i, id := range order {
		items[i] = *named[id]
	}
	return items
}

func (s *Server) storage() storageView {
	m := &s.meter
	m.mu.Lock()
	defer m.mu.Unlock()
	if time.Since(m.at) < storageFresh {
		return m.last
	}
	v := storageView{Items: s.storageItems()}
	s.jobs.mu.Lock()
	v.Jobs = len(s.jobs.finishedLocked())
	s.jobs.mu.Unlock()
	if free, total, ok := diskSpace(s.cfg.DataDir); ok {
		v.Free, v.Total = &free, &total
	}
	m.last, m.at = v, time.Now()
	return v
}

func (s *Server) storageChanged() {
	s.meter.mu.Lock()
	s.meter.at = time.Time{}
	s.meter.mu.Unlock()
}

func (s *Server) clearCaches() error {
	var failed error
	if cache := s.jobs.resultCache(); cache != nil {
		failed = cache.Clear()
	}
	for _, name := range []string{"stage-cache", "patch-preview-cache", "top-surfaces-cache"} {
		failed = errors.Join(failed, clearDir(filepath.Join(s.cfg.JobRoot, name)))
	}
	return errors.Join(failed, s.blobs.clear(uploadGrace))
}

func (s *Server) clearFinishedJobs() error {
	s.jobs.mu.Lock()
	defer s.jobs.mu.Unlock()
	for _, j := range s.jobs.finishedLocked() {
		if err := s.jobs.removeLocked(j); err != nil {
			return err
		}
	}
	return nil
}

func (s *Server) storageRoutes(mux router) {
	mux.HandleFunc("GET /api/storage", func(w http.ResponseWriter, r *http.Request) {
		w.Header().Set("Cache-Control", "no-store")
		writeJSON(w, 200, s.storage())
	})
	clearing := func(event string, clear func() error) http.HandlerFunc {
		return func(w http.ResponseWriter, r *http.Request) {
			err := clear()
			s.storageChanged()
			audit(map[string]any{"event": event, "client": s.clientIP(r), "failed": err != nil})
			if err != nil {
				fail(w, 500, "storage_not_cleared", storageCause(err))
				return
			}
			writeJSON(w, 200, s.storage())
		}
	}
	mux.HandleFunc("DELETE /api/storage/caches", clearing("caches_cleared", s.clearCaches))
	mux.HandleFunc("DELETE /api/storage/jobs", clearing("jobs_cleared", s.clearFinishedJobs))
}
