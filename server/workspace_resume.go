package main

import (
	"encoding/json"
	"errors"
	"log"
	"net/http"
	"os"
	"path/filepath"
	"regexp"
	"slices"
	"sort"
	"strconv"
	"strings"
	"time"
)

const (
	resumeFile         = "views.json"
	resumeProjectLimit = 200
	resumePlateLimit   = 64
	resumeCameraLimit  = 2 << 10
	draftLiveWindow    = 5 * time.Second
)

var (
	resumeTabs      = []string{"prepare", "preview", "device", "library"}
	resumeJobID     = regexp.MustCompile(`^[A-Za-z0-9._-]{1,160}$`)
	resumeSignature = regexp.MustCompile(`^[0-9a-f]{1,8}-[0-9a-f]{1,8}$`)
)

type resumePlate struct {
	Job       string `json:"job"`
	Signature string `json:"signature"`
}

type resumeView struct {
	Tab    string                 `json:"tab,omitempty"`
	Camera json.RawMessage        `json:"camera,omitempty"`
	Plates map[string]resumePlate `json:"plates,omitempty"`
	At     int64                  `json:"at"`
}

type resumeTable struct {
	Views map[string]*resumeView `json:"views"`
}

type resumedSlice struct {
	resumePlate
	Version uint64         `json:"version,omitempty"`
	Status  *jobStatusView `json:"status,omitempty"`
}

type resumedDraft struct {
	Metadata json.RawMessage `json:"metadata"`
	Live     bool            `json:"live,omitempty"`
}

type workspaceBootstrap struct {
	Project string                  `json:"project"`
	Record  json.RawMessage         `json:"record"`
	Drafts  []resumedDraft          `json:"drafts"`
	Tab     string                  `json:"tab,omitempty"`
	Camera  json.RawMessage         `json:"camera,omitempty"`
	Slices  map[string]resumedSlice `json:"slices,omitempty"`
}

func (st *workspaceStore) resumeTable() *resumeTable {
	if st.resume != nil {
		return st.resume
	}
	st.resume = &resumeTable{}
	raw, err := os.ReadFile(filepath.Join(st.root, resumeFile))
	if err == nil {
		err = json.Unmarshal(raw, st.resume)
	}
	if err != nil {
		if !errors.Is(err, os.ErrNotExist) {
			log.Printf("workspace resume: %v", err)
		}
		st.resume = &resumeTable{}
	}
	if st.resume.Views == nil {
		st.resume.Views = map[string]*resumeView{}
	}
	return st.resume
}

func (st *workspaceStore) saveResume(d *workspaceData) error {
	t := st.resumeTable()
	ids := make([]string, 0, len(t.Views))
	for id := range t.Views {
		if p, ok := d.Projects[id]; !ok || p.Record == nil {
			delete(t.Views, id)
			continue
		}
		ids = append(ids, id)
	}
	sort.Slice(ids, func(i, j int) bool { return t.Views[ids[i]].At > t.Views[ids[j]].At })
	for _, id := range ids[min(len(ids), resumeProjectLimit):] {
		delete(t.Views, id)
	}
	raw, err := json.Marshal(t)
	if err != nil {
		return err
	}
	return writeFileAtomic(filepath.Join(st.root, resumeFile), raw)
}

func listedRecord(p workspaceProject) json.RawMessage {
	var record map[string]json.RawMessage
	if json.Unmarshal(p.Record, &record) != nil {
		return servedRecord(p)
	}
	record["meta"] = projectMeta(p)
	raw, err := json.Marshal(record)
	if err != nil {
		return servedRecord(p)
	}
	return raw
}

func (st *workspaceStore) resumedDrafts(d *workspaceData, id, session string) []resumedDraft {
	out, now := []resumedDraft{}, time.Now()
	lease := st.leaseTable()[id]
	held := lease.state(now) == leaseHeld && lease.Session != session
	for _, draft := range d.Drafts {
		var meta struct {
			ProjectID string `json:"projectId"`
		}
		if json.Unmarshal(draft.Metadata, &meta) == nil && meta.ProjectID == id {
			out = append(out, resumedDraft{draft.Metadata, held && now.UnixMilli()-draft.UpdatedAt < draftLiveWindow.Milliseconds()})
		}
	}
	return out
}

func (s *Server) resumedSlices(r *http.Request, plates map[string]resumePlate, versions *versionIndex) map[string]resumedSlice {
	out := map[string]resumedSlice{}
	for index, plate := range plates {
		slice := resumedSlice{resumePlate: plate}
		if j := s.jobs.Get(plate.Job); j != nil && s.ownsJob(r, j) {
			if j.State() != StateDone {
				continue
			}
			view := statusView(j.View())
			slice.Status = &view
		} else if versions != nil {
			for _, v := range versions.Versions {
				if v.Slice != nil && v.Slice.Job == plate.Job {
					slice.Version = v.ID
				}
			}
		}
		if slice.Status != nil || slice.Version != 0 {
			out[index] = slice
		}
	}
	return out
}

func (s *Server) workspaceBootstrap(r *http.Request, id string) *workspaceBootstrap {
	st := s.workspace
	st.mu.Lock()
	d, err := st.read()
	if err != nil {
		st.mu.Unlock()
		return nil
	}
	id, err = canonicalWorkspaceProject(d, id)
	p, ok := d.Projects[id]
	if err != nil || !ok || p.Archived || p.Record == nil {
		st.mu.Unlock()
		return nil
	}
	out := &workspaceBootstrap{Project: id, Record: listedRecord(p), Drafts: st.resumedDrafts(d, id, r.Header.Get(sessionHeader))}
	plates := map[string]resumePlate{}
	if view := st.resumeTable().Views[id]; view != nil {
		out.Tab, out.Camera = view.Tab, view.Camera
		for index, plate := range view.Plates {
			plates[index] = plate
		}
	}
	st.mu.Unlock()
	out.Slices = s.resumedSlices(r, plates, p.Versions)
	return out
}

func validResumeCamera(raw json.RawMessage) bool {
	var camera struct {
		Position []float64 `json:"position"`
		Target   []float64 `json:"target"`
	}
	return len(raw) <= resumeCameraLimit && json.Unmarshal(raw, &camera) == nil && len(camera.Position) == 3 && len(camera.Target) == 3
}

func (s *Server) getWorkspace(w http.ResponseWriter, r *http.Request) {
	id := r.URL.Query().Get("project")
	if id == "" {
		writeJSON(w, 200, map[string]any{"project": ""})
		return
	}
	boot := s.workspaceBootstrap(r, id)
	if boot == nil {
		workspaceFailure(w, 404, "project_missing", "Project not found.", "open_projects", 0)
		return
	}
	writeJSON(w, 200, boot)
}

func (s *Server) patchWorkspace(w http.ResponseWriter, r *http.Request) {
	var in struct {
		Project string                 `json:"project"`
		Tab     string                 `json:"tab"`
		Camera  json.RawMessage        `json:"camera"`
		Plates  map[string]resumePlate `json:"plates"`
	}
	if !workspaceDecode(w, r, &in) {
		return
	}
	bad := in.Tab != "" && !slices.Contains(resumeTabs, in.Tab) || len(in.Camera) > 0 && !validResumeCamera(in.Camera) || len(in.Plates) > resumePlateLimit
	for index, plate := range in.Plates {
		if n, err := strconv.Atoi(index); err != nil || n < 1 || !resumeJobID.MatchString(plate.Job) || !resumeSignature.MatchString(plate.Signature) {
			bad = true
		}
	}
	if bad {
		workspaceFailure(w, 400, "workspace_invalid", "That workspace view can't be saved.", "reload", 0)
		return
	}
	if in.Project == "" {
		w.WriteHeader(http.StatusNoContent)
		return
	}
	st := s.workspace
	st.locked(w, func(d *workspaceData) {
		id, err := canonicalWorkspaceProject(d, in.Project)
		if p, ok := d.Projects[id]; err != nil || !ok || p.Archived || p.Record == nil {
			workspaceFailure(w, 404, "project_missing", "Project not found.", "open_projects", 0)
			return
		}
		if in.Tab == "" && len(in.Camera) == 0 && len(in.Plates) == 0 {
			w.WriteHeader(http.StatusNoContent)
			return
		}
		t := st.resumeTable()
		view := t.Views[id]
		if view == nil {
			view = &resumeView{}
			t.Views[id] = view
		}
		if in.Tab != "" {
			view.Tab = in.Tab
		}
		if len(in.Camera) > 0 {
			view.Camera = in.Camera
		}
		for index, plate := range in.Plates {
			if view.Plates == nil {
				view.Plates = map[string]resumePlate{}
			}
			if view.Plates[index] != plate && (len(view.Plates) < resumePlateLimit || view.Plates[index].Job != "") {
				view.Plates[index] = plate
			}
		}
		view.At = time.Now().UnixMilli()
		if err := st.saveResume(d); err != nil {
			workspaceFailure(w, storageStatus(err), "workspace_write_failed", "Couldn't save the workspace view ("+storageCause(err)+").", storageStep(err), 0)
			return
		}
		w.WriteHeader(204)
	})
}

func (s *Server) projectChanged(id string, p workspaceProject, session string) {
	if session != mcpSession && !strings.HasPrefix(session, "script-") || p.Archived || p.Record == nil {
		return
	}
	s.live.announce("project", id, map[string]any{"project": id, "revision": p.Revision, "meta": projectMeta(p)})
}
