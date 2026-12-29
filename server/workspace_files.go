package main

import (
	"bytes"
	"encoding/json"
	"errors"
	"fmt"
	"log"
	"os"
	"path/filepath"
	"time"
)

const (
	workspaceFile       = "workspace.json"
	workspaceFileSchema = 2
	projectFiles        = "projects"
	draftFiles          = "drafts"
	splitRetry          = 10 * time.Second
)

type workspaceIndex struct {
	workspaceData
	Schema   int               `json:"schema"`
	Projects *struct{}         `json:"projects,omitempty"`
	Drafts   *struct{}         `json:"drafts,omitempty"`
	Placed   map[string]string `json:"placed"`
}

type storedRecord[V any] struct {
	ID        string            `json:"id"`
	Value     V                 `json:"value"`
	Operation string            `json:"operation,omitempty"`
	Receipt   *workspaceReceipt `json:"receipt,omitempty"`
}

func encodeStored(v any) ([]byte, error) {
	var b bytes.Buffer
	e := json.NewEncoder(&b)
	e.SetEscapeHTML(false)
	err := e.Encode(v)
	return b.Bytes(), err
}

func recordFile(id string) string { return workspaceDigest(id) + ".json" }

func (d *workspaceData) index(operations map[string]workspaceReceipt) ([]byte, error) {
	x := workspaceIndex{workspaceData: *d, Schema: workspaceFileSchema, Placed: map[string]string{}}
	x.Operations = operations
	for id, p := range d.Projects {
		if p.Folder != "" {
			x.Placed[id] = p.Folder
		}
	}
	return encodeStored(x)
}

func loadWorkspace(root string) (d *workspaceData, legacy []byte, err error) {
	x := workspaceIndex{workspaceData: *newWorkspaceData()}
	raw, err := os.ReadFile(filepath.Join(root, workspaceFile))
	if err != nil && !errors.Is(err, os.ErrNotExist) {
		return nil, nil, err
	}
	if raw != nil {
		var head struct {
			Schema int `json:"schema"`
		}
		if err := json.Unmarshal(raw, &head); err != nil {
			return nil, nil, err
		}
		if head.Schema != workspaceFileSchema {
			d, err := decodeWorkspace(raw)
			return d, raw, err
		}
		if err := json.Unmarshal(raw, &x); err != nil {
			return nil, nil, err
		}
	}
	d = &x.workspaceData
	if d.Operations == nil {
		d.Operations = map[string]workspaceReceipt{}
	}
	if d.Projects, err = readRecords[workspaceProject](root, projectFiles, d.Operations); err != nil {
		return nil, nil, err
	}
	if d.Drafts, err = readRecords[workspaceDraft](root, draftFiles, d.Operations); err != nil {
		return nil, nil, err
	}
	for id, folder := range x.Placed {
		if p, ok := d.Projects[id]; ok {
			p.Folder = folder
			d.Projects[id] = p
		}
	}
	return d, nil, d.check()
}

func readRecords[V any](root, kind string, receipts map[string]workspaceReceipt) (map[string]V, error) {
	out := map[string]V{}
	entries, err := os.ReadDir(filepath.Join(root, kind))
	if err != nil && !errors.Is(err, os.ErrNotExist) {
		return nil, err
	}
	for _, e := range entries {
		if len(e.Name()) != len(recordFile("")) || filepath.Ext(e.Name()) != ".json" {
			continue
		}
		raw, err := os.ReadFile(filepath.Join(root, kind, e.Name()))
		if err != nil {
			return nil, err
		}
		var r storedRecord[V]
		if err := json.Unmarshal(raw, &r); err != nil {
			return nil, fmt.Errorf("%s/%s: %w", kind, e.Name(), err)
		}
		if e.Name() != recordFile(r.ID) {
			log.Printf("workspace: %s/%s holds %s, which belongs in another file; skipped", kind, e.Name(), r.ID)
			continue
		}
		out[r.ID] = r.Value
		if r.Receipt != nil {
			receipts[r.Operation] = *r.Receipt
		}
	}
	return out, nil
}

func sameBytes(a, b []byte) bool { return len(a) == len(b) && (len(a) == 0 || &a[0] == &b[0]) }

func sameProject(a, b workspaceProject) bool {
	return a.Revision == b.Revision && a.Archived == b.Archived && a.Versions == b.Versions && sameBytes(a.Record, b.Record)
}

func sameDraft(a, b workspaceDraft) bool {
	return a.ID == b.ID && a.Sequence == b.Sequence && a.UpdatedAt == b.UpdatedAt && sameBytes(a.Document, b.Document) && sameBytes(a.Metadata, b.Metadata)
}

func changedRecords[V any](before, now map[string]V, same func(a, b V) bool) (changed, gone []string) {
	for _, id := range sortedKeys(now) {
		if old, ok := before[id]; !ok || !same(old, now[id]) {
			changed = append(changed, id)
		}
	}
	for _, id := range sortedKeys(before) {
		if _, ok := now[id]; !ok {
			gone = append(gone, id)
		}
	}
	return changed, gone
}

func writeRecord[V any](root, kind string, r storedRecord[V]) error {
	raw, err := encodeStored(r)
	if err != nil {
		return err
	}
	return durableWrite(filepath.Join(root, kind, recordFile(r.ID)), raw)
}

func (st *workspaceStore) writeRecords(d *workspaceData, projects, drafts []string, operation string, receipt *workspaceReceipt) error {
	for _, id := range projects {
		p := d.Projects[id]
		p.Folder = ""
		if err := writeRecord(st.root, projectFiles, storedRecord[workspaceProject]{id, p, operation, receipt}); err != nil {
			return err
		}
	}
	for _, id := range drafts {
		if err := writeRecord(st.root, draftFiles, storedRecord[workspaceDraft]{id, d.Drafts[id], operation, receipt}); err != nil {
			return err
		}
	}
	return nil
}

func (st *workspaceStore) writeIndex(d *workspaceData) error {
	raw, err := d.index(d.Operations)
	if err != nil {
		return err
	}
	return durableWrite(filepath.Join(st.root, workspaceFile), raw)
}

func (st *workspaceStore) removeRecords(kind string, ids []string) error {
	if len(ids) == 0 {
		return nil
	}
	dir := filepath.Join(st.root, kind)
	for _, id := range ids {
		if err := os.Remove(filepath.Join(dir, recordFile(id))); err != nil && !errors.Is(err, os.ErrNotExist) {
			return err
		}
	}
	return syncWorkspaceDirectory(dir)
}

func (st *workspaceStore) save(d *workspaceData) error {
	if st.blocked != nil {
		return st.blocked
	}
	before, written := st.cached, st.index
	st.cached, st.index, st.views = nil, nil, nil
	if before == nil {
		before = newWorkspaceData()
	}
	index, err := d.index(nil)
	if err != nil {
		return err
	}
	var operation string
	var receipt *workspaceReceipt
	for op, r := range d.Operations {
		if _, known := before.Operations[op]; !known && (receipt == nil || r.Seq > receipt.Seq) {
			operation, receipt = op, &r
		}
	}
	projects, goneProjects := changedRecords(before.Projects, d.Projects, sameProject)
	drafts, goneDrafts := changedRecords(before.Drafts, d.Drafts, sameDraft)
	if err := st.writeRecords(d, projects, drafts, operation, receipt); err != nil {
		return err
	}
	carried := receipt == nil || len(projects)+len(drafts) == 1
	if !carried || len(goneProjects)+len(goneDrafts) > 0 || !bytes.Equal(index, written) {
		if err := st.writeIndex(d); err != nil {
			return err
		}
	}
	if err := errors.Join(st.removeRecords(projectFiles, goneProjects), st.removeRecords(draftFiles, goneDrafts)); err != nil {
		return err
	}
	st.remember(d, index)
	return nil
}

func (st *workspaceStore) remember(d *workspaceData, index []byte) {
	if info, err := os.Stat(filepath.Join(st.root, workspaceFile)); err == nil {
		st.cached, st.index, st.stamp = d.clone(), index, fileStamp(info)
	}
}

func (st *workspaceStore) moveAside(stamp string) error {
	for _, kind := range []string{projectFiles, draftFiles} {
		dir := filepath.Join(st.root, kind)
		if entries, err := os.ReadDir(dir); errors.Is(err, os.ErrNotExist) || err == nil && len(entries) == 0 {
			continue
		} else if err != nil {
			return err
		}
		aside := kind + ".before-" + stamp
		if err := os.Rename(dir, filepath.Join(st.root, aside)); err != nil {
			return err
		}
		log.Printf("workspace: %s already held files %s does not know; kept as %s", kind, workspaceFile, aside)
	}
	return nil
}

func (st *workspaceStore) split(d *workspaceData, legacy []byte, stamp, backup string) error {
	st.cached, st.index, st.views = nil, nil, nil
	if err := st.moveAside(stamp); err != nil {
		return errors.Join(err, os.Remove(backup))
	}
	err := st.writeRecords(d, sortedKeys(d.Projects), sortedKeys(d.Drafts), "", nil)
	if err == nil {
		err = st.checkSplit(d)
	}
	if err == nil {
		err = st.writeIndex(d)
	}
	if err != nil {
		if raw, readErr := os.ReadFile(filepath.Join(st.root, workspaceFile)); readErr != nil || !bytes.Equal(raw, legacy) {
			return err
		}
		return errors.Join(err, os.RemoveAll(filepath.Join(st.root, projectFiles)), os.RemoveAll(filepath.Join(st.root, draftFiles)), os.Remove(backup))
	}
	index, err := d.index(nil)
	if err != nil {
		return err
	}
	st.remember(d, index)
	return nil
}

func (st *workspaceStore) checkSplit(d *workspaceData) error {
	back, err := *d, error(nil)
	if back.Projects, err = readRecords[workspaceProject](st.root, projectFiles, map[string]workspaceReceipt{}); err != nil {
		return err
	}
	if back.Drafts, err = readRecords[workspaceDraft](st.root, draftFiles, map[string]workspaceReceipt{}); err != nil {
		return err
	}
	for id, p := range back.Projects {
		p.Folder = d.Projects[id].Folder
		back.Projects[id] = p
	}
	want, err := encodeStored(d)
	if err != nil {
		return err
	}
	if got, err := encodeStored(back); err != nil || !bytes.Equal(got, want) {
		return errors.Join(err, errors.New("the project and draft files don't match "+workspaceFile))
	}
	return nil
}

func (st *workspaceStore) freshData() (*workspaceData, error) {
	if st.fresh == nil {
		d := newWorkspaceData()
		if _, err := migrateWorkspace(d, time.Now(), st.root); err != nil {
			return nil, fmt.Errorf("workspace migration: %w", err)
		}
		st.fresh = d
	}
	return st.fresh.clone(), nil
}

func (st *workspaceStore) read() (*workspaceData, error) {
	info, err := os.Stat(filepath.Join(st.root, workspaceFile))
	if err != nil && !errors.Is(err, os.ErrNotExist) {
		return nil, err
	}
	if err == nil && st.cached != nil && st.stamp == fileStamp(info) && (st.blocked == nil || time.Since(st.blockedAt) < splitRetry) {
		return st.cached.clone(), nil
	}
	found := err == nil
	st.cached, st.index, st.views, st.blocked = nil, nil, nil, nil
	d, legacy, err := loadWorkspace(st.root)
	if err != nil {
		return nil, err
	}
	if !found {
		fresh, err := st.freshData()
		if err != nil || len(d.Projects)+len(d.Drafts) == 0 {
			return fresh, err
		}
		d.Migrations = fresh.Migrations
		st.cached = d.clone()
		return d, nil
	}
	original, loaded := legacy, d.clone()
	before := len(d.Migrations)
	ran, err := migrateWorkspace(d, time.Now(), st.root)
	if err != nil {
		return nil, fmt.Errorf("workspace migration: %w (nothing was recorded; it runs again on the next read)", err)
	}
	if legacy == nil && len(ran) == 0 {
		index, err := d.index(nil)
		if err != nil {
			return nil, err
		}
		st.cached, st.index, st.stamp = loaded, index, fileStamp(info)
		return d, nil
	}
	if legacy == nil {
		if original, err = encodeStored(loaded); err != nil {
			return nil, err
		}
	}
	encoded, err := encodeStored(d)
	if err == nil {
		_, err = decodeWorkspace(encoded)
	}
	if err != nil {
		return nil, fmt.Errorf("workspace migration %v: the result does not read back, nothing changed: %w", ran, err)
	}
	stamp := time.Now().UTC().Format("20060102T150405Z")
	backup := fmt.Sprintf("workspace.v%d.%s.json", d.Schema, stamp)
	backupPath := filepath.Join(st.root, backup)
	if err = writeBackup(backupPath, original); err != nil {
		err = fmt.Errorf("the backup %s could not be written, nothing changed: %w", backup, err)
	} else if legacy != nil {
		err = st.split(d, legacy, stamp, backupPath)
	} else {
		st.cached = loaded
		err = st.save(d)
	}
	if err != nil && legacy == nil {
		return nil, fmt.Errorf("workspace migration: %w", err)
	}
	if err != nil {
		log.Printf("workspace: projects and drafts could not get their own files; they stay readable and saving is off until they can: %v", err)
		st.cached, st.stamp, st.blocked, st.blockedAt = d.clone(), fileStamp(info), err, time.Now()
		return d, nil
	}
	if legacy != nil {
		log.Printf("workspace: %d projects and %d drafts now have their own files", len(d.Projects), len(d.Drafts))
	}
	log.Printf("workspace: ran migrations %v (%d recorded before), backup %s", ran, before, backup)
	return d, nil
}
