package main

import (
	"archive/zip"
	"bytes"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"log"
	"mime"
	"net/http"
	"os"
	"path"
	"path/filepath"
	"strings"
	"time"

	"github.com/OrcaSlicer/OrcaSlicer/server/resolve"
)

const backupFormat = "pancakeslicer-backup"
const maxBackupBytes = 64 << 20

type backupInfo struct {
	Format  string    `json:"format"`
	Version int       `json:"version"`
	Created time.Time `json:"created"`
	Build   string    `json:"build"`
}

type backupReport struct {
	Settings    int      `json:"settings"`
	Profiles    int      `json:"profiles"`
	Preferences bool     `json:"preferences"`
	Heads       int      `json:"heads"`
	Printers    int      `json:"printers"`
	Skipped     []string `json:"skipped"`
}

var libraryRecordKinds = []string{"printers", "filaments", "processes", "calibrations"}

func (s *Server) writeBackup() ([]byte, error) {
	var out bytes.Buffer
	archive := zip.NewWriter(&out)
	now := time.Now().UTC()
	add := func(name string, raw []byte) error {
		w, err := archive.CreateHeader(&zip.FileHeader{Name: name, Method: zip.Deflate, Modified: now})
		if err == nil {
			_, err = w.Write(raw)
		}
		return err
	}
	addJSON := func(name string, value any) error {
		raw, err := json.MarshalIndent(value, "", "  ")
		if err != nil {
			return err
		}
		return add(name, append(raw, '\n'))
	}
	_, build := buildVersion()
	if err := addJSON("backup.json", backupInfo{backupFormat, 1, now, build}); err != nil {
		return nil, err
	}
	l := s.cfg.Live
	l.mu.Lock()
	saved := l.saved
	l.mu.Unlock()
	if err := addJSON("settings.json", settingsDocument{Schema: 1, Settings: saved}); err != nil {
		return nil, err
	}
	s.library.mu.Lock()
	e, err := s.library.read()
	s.library.mu.Unlock()
	if err == nil {
		err = addJSON("library.json", libraryEnvelope{Document: e.Document, Operations: map[string]libraryReceipt{}, Writer: e.Writer})
	}
	if err != nil {
		return nil, err
	}
	s.workspace.mu.Lock()
	d, err := s.workspace.read()
	s.workspace.mu.Unlock()
	if err != nil {
		return nil, err
	}
	if v, ok := d.Values["preferences"]; ok {
		if err := addJSON("preferences.json", v.Document); err != nil {
			return nil, err
		}
	}
	heads, err := os.ReadDir(userHeadDir(s.cfg))
	if err != nil && !errors.Is(err, os.ErrNotExist) {
		return nil, err
	}
	for _, entry := range heads {
		id, ok := strings.CutSuffix(entry.Name(), ".json")
		if !ok || !userHeadID.MatchString(id) {
			continue
		}
		raw, err := os.ReadFile(filepath.Join(userHeadDir(s.cfg), entry.Name()))
		if err == nil {
			err = add("heads/"+entry.Name(), raw)
		}
		if err != nil {
			return nil, err
		}
	}
	connections := []storedPrinter{}
	m := s.sends
	m.mu.Lock()
	if m.store != nil {
		for _, p := range m.store.printers {
			connections = append(connections, m.store.stored(p))
		}
	}
	m.mu.Unlock()
	if err := addJSON("printers.json", map[string]any{"connections": connections}); err != nil {
		return nil, err
	}
	if err := archive.Close(); err != nil {
		return nil, err
	}
	return out.Bytes(), nil
}

type backupFiles struct {
	settings    settingsDocument
	library     []byte
	preferences json.RawMessage
	heads       map[string][]byte
	connections []storedPrinter
}

func readBackup(raw []byte) (*backupFiles, error) {
	archive, err := zip.NewReader(bytes.NewReader(raw), int64(len(raw)))
	if err != nil {
		return nil, errors.New("it isn't a PancakeSlicer backup file")
	}
	files, left := map[string][]byte{}, int64(maxBackupBytes)
	for _, entry := range archive.File {
		if entry.FileInfo().IsDir() {
			continue
		}
		in, err := entry.Open()
		if err != nil {
			return nil, err
		}
		content, err := io.ReadAll(io.LimitReader(in, left+1))
		in.Close()
		if err != nil {
			return nil, err
		}
		if left -= int64(len(content)); left < 0 {
			return nil, errors.New("it is too large")
		}
		files[entry.Name] = content
	}
	var info backupInfo
	if json.Unmarshal(files["backup.json"], &info) != nil || info.Format != backupFormat {
		return nil, errors.New("it isn't a PancakeSlicer backup file")
	}
	if info.Version != 1 {
		return nil, errors.New("a newer PancakeSlicer made it")
	}
	out := &backupFiles{library: files["library.json"], preferences: files["preferences.json"], heads: map[string][]byte{}}
	if raw, ok := files["settings.json"]; ok && json.Unmarshal(raw, &out.settings) != nil {
		return nil, errors.New("its settings are damaged")
	}
	var document map[string]json.RawMessage
	if out.preferences != nil && (json.Unmarshal(out.preferences, &document) != nil || document == nil) {
		return nil, errors.New("its preferences are damaged")
	}
	var printers struct {
		Connections []storedPrinter `json:"connections"`
	}
	if raw, ok := files["printers.json"]; ok && json.Unmarshal(raw, &printers) != nil {
		return nil, errors.New("its printer connections are damaged")
	}
	out.connections = printers.Connections
	for name, content := range files {
		if id, ok := strings.CutSuffix(path.Base(name), ".json"); ok && path.Dir(name) == "heads" && userHeadID.MatchString(id) && json.Valid(content) {
			out.heads[id] = content
		}
	}
	return out, nil
}

func (s *Server) upgradedLibrary(raw []byte) (map[string]json.RawMessage, error) {
	dir, err := os.MkdirTemp("", "pancakeslicer-backup-*")
	if err != nil {
		return nil, err
	}
	defer os.RemoveAll(dir)
	if err := os.WriteFile(filepath.Join(dir, libraryFile), raw, 0600); err != nil {
		return nil, err
	}
	l := &libraryStore{dir: dir, swap: s.library.swap, extruders: s.library.extruders, toolheads: s.library.toolheads, catalog: s.catalog}
	e, err := l.read()
	if err != nil {
		return nil, err
	}
	var schema int
	if json.Unmarshal(e.Document["schema"], &schema) != nil || schema > librarySchema {
		return nil, errors.New("a newer PancakeSlicer saved these profiles")
	}
	_, err = s.catalog.ReadLibrary(e.Document)
	return e.Document, err
}

func mergeRecords(restored, current json.RawMessage) (json.RawMessage, int, error) {
	var incoming, existing []json.RawMessage
	if restored != nil {
		if err := json.Unmarshal(restored, &incoming); err != nil {
			return nil, 0, err
		}
	}
	if current != nil {
		if err := json.Unmarshal(current, &existing); err != nil {
			return nil, 0, err
		}
	}
	identity := func(raw json.RawMessage) string {
		var record struct {
			ID string `json:"id"`
		}
		json.Unmarshal(raw, &record)
		return record.ID
	}
	known := map[string]bool{}
	merged := append([]json.RawMessage{}, incoming...)
	for _, raw := range incoming {
		known[identity(raw)] = true
	}
	for _, raw := range existing {
		if !known[identity(raw)] {
			merged = append(merged, raw)
		}
	}
	raw, err := json.Marshal(merged)
	return raw, len(incoming), err
}

func (s *Server) restoreLibrary(document map[string]json.RawMessage) (int, error) {
	l := s.library
	l.mu.Lock()
	defer l.mu.Unlock()
	e, err := l.read()
	if err != nil {
		return 0, err
	}
	count := 0
	for _, kind := range libraryRecordKinds {
		merged, n, err := mergeRecords(document[kind], e.Document[kind])
		if err != nil {
			return 0, err
		}
		document[kind] = merged
		if kind != "calibrations" {
			count += n
		}
	}
	for key, value := range e.Document {
		if _, ok := document[key]; !ok {
			document[key] = value
		}
	}
	delete(document, "epoch")
	if epoch, ok := e.Document["epoch"]; ok {
		document["epoch"] = epoch
	}
	document["revision"] = json.RawMessage(fmt.Sprint(resolve.LibraryRevision(e.Document) + 1))
	if _, err := l.catalog.ReadLibrary(document); err != nil {
		return 0, err
	}
	live := filepath.Join(l.dir, libraryFile)
	if raw, err := os.ReadFile(live); err == nil {
		aside := fmt.Sprintf("library.before-import.%s.json", time.Now().UTC().Format("20060102T150405Z"))
		if err := writeBackup(filepath.Join(l.dir, aside), raw); err != nil {
			return 0, err
		}
		log.Printf("profile library: kept the library from before the import as %s", aside)
	} else if !errors.Is(err, os.ErrNotExist) {
		return 0, err
	}
	e.Document = document
	if err := l.write(e); err != nil {
		return 0, err
	}
	go s.reconcileConnections(document, "backup import")
	return count, nil
}

func (s *Server) restorePreferences(document json.RawMessage) error {
	st := s.workspace
	st.mu.Lock()
	defer st.mu.Unlock()
	d, err := st.read()
	if err != nil {
		return err
	}
	d.Values["preferences"] = workspaceValue{d.Values["preferences"].Revision + 1, document}
	return st.save(d)
}

func (s *Server) restoreConnections(connections []storedPrinter) (added int, skipped []string) {
	m := s.sends
	m.mu.Lock()
	defer m.mu.Unlock()
	if m.store == nil {
		if len(connections) > 0 {
			skipped = append(skipped, "printers")
		}
		return 0, skipped
	}
	next := m.store.printers
	for _, sp := range connections {
		known := false
		for _, p := range next {
			known = known || p.id == sp.ID || sp.Printer != "" && p.Printer == sp.Printer || sp.Serial != "" && p.Serial == sp.Serial
		}
		if known {
			continue
		}
		p, err := m.store.config(sp)
		if err != nil {
			skipped = append(skipped, sp.Name)
			continue
		}
		m.watchTrust(p)
		next = append(next[:len(next):len(next)], p)
		added++
	}
	if added == 0 {
		return 0, skipped
	}
	before := m.store.printers
	m.store.printers = next
	if err := m.store.save(); err != nil {
		m.store.printers = before
		return 0, append(skipped, "printers")
	}
	if m.store.hosts != nil {
		m.conns = next
	}
	m.hub.changed()
	return added, skipped
}

func (s *Server) restoreBackup(b *backupFiles, allow func(*Config) error) (*backupReport, error) {
	report := &backupReport{Skipped: []string{}}
	if b.library != nil {
		document, err := s.upgradedLibrary(b.library)
		if err == nil {
			report.Profiles, err = s.restoreLibrary(document)
		}
		if err != nil {
			return nil, err
		}
	}
	if b.preferences != nil {
		if err := s.restorePreferences(b.preferences); err != nil {
			return nil, err
		}
		report.Preferences = true
	}
	s.userHeadsMu.Lock()
	for id, raw := range b.heads {
		target := filepath.Join(userHeadDir(s.cfg), id+".json")
		if current, err := os.ReadFile(target); err == nil && bytes.Equal(current, raw) {
			continue
		}
		if err := durableWrite(target, raw); err != nil {
			s.userHeadsMu.Unlock()
			return nil, err
		}
		report.Heads++
	}
	s.userHeadsMu.Unlock()
	added, skipped := s.restoreConnections(b.connections)
	report.Printers, report.Skipped = added, append(report.Skipped, skipped...)
	for _, def := range settingDefs {
		value, ok := b.settings.Settings[def.key]
		if !ok || def.restart {
			continue
		}
		if err := s.cfg.Live.update(map[string]json.RawMessage{def.key: value}, allow); err != nil {
			log.Printf("backup import: %s was skipped: %v", def.key, err)
			report.Skipped = append(report.Skipped, def.key)
			continue
		}
		report.Settings++
	}
	return report, nil
}

func (s *Server) backupRoutes(mux router) {
	mux.HandleFunc("GET /api/backup", func(w http.ResponseWriter, r *http.Request) {
		raw, err := s.writeBackup()
		if err != nil {
			fail(w, 500, "backup_failed", storageCause(err))
			return
		}
		name := "pancakeslicer-backup-" + time.Now().Format("2006-01-02") + ".zip"
		w.Header().Set("Content-Type", "application/zip")
		w.Header().Set("Content-Disposition", mime.FormatMediaType("attachment", map[string]string{"filename": name}))
		w.Header().Set("Cache-Control", "no-store")
		w.Write(raw)
	})
	mux.HandleFunc("POST /api/backup", func(w http.ResponseWriter, r *http.Request) {
		raw, err := io.ReadAll(http.MaxBytesReader(w, r.Body, maxBackupBytes))
		if err != nil {
			fail(w, 413, "backup_invalid", "it is too large")
			return
		}
		files, err := readBackup(raw)
		if err != nil {
			fail(w, 400, "backup_invalid", err.Error())
			return
		}
		report, err := s.restoreBackup(files, s.keepsAccess(r))
		if err != nil {
			log.Printf("backup import: %v", err)
			fail(w, storageStatus(err), "backup_not_restored", strings.TrimSuffix(err.Error(), "."))
			return
		}
		audit(map[string]any{"event": "backup_imported", "client": s.clientIP(r), "report": report})
		s.storageChanged()
		writeJSON(w, 200, report)
	})
}
