package main

import (
	"bytes"
	"encoding/json"
	"fmt"
	"io"
	"net/http"
	"slices"
	"strings"

	"github.com/OrcaSlicer/OrcaSlicer/server/resolve"
)

type libraryItem struct {
	Kind     string          `json:"kind"`
	Revision uint64          `json:"revision" doc:"Library revision after this call"`
	Item     json.RawMessage `json:"item"`
}

type libraryItems struct {
	Kind     string            `json:"kind"`
	Revision uint64            `json:"revision"`
	Items    []json.RawMessage `json:"items"`
}

var libraryKinds = []string{"printers", "filaments", "processes", "calibrations"}

func mergePatch(target, patch json.RawMessage) json.RawMessage {
	var change map[string]json.RawMessage
	if json.Unmarshal(patch, &change) != nil || change == nil {
		return patch
	}
	var into map[string]json.RawMessage
	if json.Unmarshal(target, &into) != nil || into == nil {
		into = map[string]json.RawMessage{}
	}
	for key, value := range change {
		if string(bytes.TrimSpace(value)) == "null" {
			delete(into, key)
			continue
		}
		into[key] = mergePatch(into[key], value)
	}
	out, _ := json.Marshal(into)
	return out
}

func recordID(raw json.RawMessage) (id, name string) {
	var probe struct {
		ID   string `json:"id"`
		Name string `json:"name"`
	}
	_ = json.Unmarshal(raw, &probe)
	return probe.ID, probe.Name
}

func itemRevision(raw json.RawMessage) uint64 {
	var probe struct {
		Revision uint64 `json:"revision"`
	}
	_ = json.Unmarshal(raw, &probe)
	return probe.Revision
}

func findRecord(list []json.RawMessage, key string) int {
	if at := slices.IndexFunc(list, func(raw json.RawMessage) bool { id, _ := recordID(raw); return id == key }); at >= 0 {
		return at
	}
	return slices.IndexFunc(list, func(raw json.RawMessage) bool { _, name := recordID(raw); return name == key && key != "" })
}

func (s *Server) libraryList(w http.ResponseWriter, kind string) (map[string]json.RawMessage, []json.RawMessage, bool) {
	if !slices.Contains(libraryKinds, kind) {
		fail(w, 404, "library_item_invalid", "Library lists are printers, filaments, processes and calibrations.")
		return nil, nil, false
	}
	l := s.library
	l.mu.Lock()
	e, err := l.read()
	l.mu.Unlock()
	if err != nil {
		libraryFailure(w, 503, "library_unavailable", "Couldn't read profiles: "+storageCause(err), "retry_storage", 0)
		return nil, nil, false
	}
	document := map[string]json.RawMessage{}
	for key, value := range e.Document {
		document[key] = value
	}
	list := []json.RawMessage{}
	_ = json.Unmarshal(document[kind], &list)
	return document, list, true
}

func (s *Server) listLibraryItems(w http.ResponseWriter, r *http.Request) {
	kind := r.PathValue("kind")
	if document, list, ok := s.libraryList(w, kind); ok {
		writeJSON(w, 200, libraryItems{kind, resolve.LibraryRevision(document), list})
	}
}

func (s *Server) getLibraryItem(w http.ResponseWriter, r *http.Request) {
	kind := r.PathValue("kind")
	document, list, ok := s.libraryList(w, kind)
	if !ok {
		return
	}
	at := findRecord(list, r.PathValue("id"))
	if at < 0 {
		fail(w, 404, "library_item_invalid", "Couldn't find that in the library.")
		return
	}
	writeJSON(w, 200, libraryItem{kind, resolve.LibraryRevision(document), list[at]})
}

func (s *Server) changeLibraryItem(w http.ResponseWriter, r *http.Request) {
	kind := r.PathValue("kind")
	var body json.RawMessage
	if r.Method != "DELETE" {
		raw, err := io.ReadAll(http.MaxBytesReader(w, r.Body, 1<<20))
		var object map[string]json.RawMessage
		if err != nil || json.Unmarshal(raw, &object) != nil || object == nil {
			fail(w, 400, "library_item_invalid", "Send the library item as a JSON object.")
			return
		}
		body = raw
	}
	document, list, ok := s.libraryList(w, kind)
	if !ok {
		return
	}
	id, status := r.PathValue("id"), 200
	if r.Method == "POST" {
		status = 201
		prefix := map[bool]string{true: "calibration:", false: "profile:"}[kind == "calibrations"]
		if id, _ = recordID(body); id == "" {
			id = prefix + newSendID()
		} else if !strings.HasPrefix(id, prefix) {
			fail(w, 400, "library_item_invalid", "Start the ID with "+prefix+", or leave it out to get one.")
			return
		}
		body = mergePatch(body, json.RawMessage(fmt.Sprintf(`{"id":%q,"revision":0}`, id)))
		if slices.ContainsFunc(list, func(raw json.RawMessage) bool { had, _ := recordID(raw); return had == id }) {
			fail(w, 409, "library_item_invalid", "The library already has something with that ID.")
			return
		}
		list = append(list, body)
	} else {
		at := findRecord(list, id)
		if at < 0 {
			fail(w, 404, "library_item_invalid", "Couldn't find that in the library.")
			return
		}
		id, _ = recordID(list[at])
		if r.Method == "DELETE" {
			list = slices.Delete(list, at, at+1)
		} else {
			next := mergePatch(list[at], body)
			if now, _ := recordID(next); now != id {
				fail(w, 400, "library_item_invalid", "An item's ID can't change.")
				return
			}
			list[at] = mergePatch(next, json.RawMessage(fmt.Sprintf(`{"revision":%d}`, itemRevision(list[at])+1)))
		}
	}
	document[kind], _ = json.Marshal(list)
	saved := &captured{header: http.Header{}}
	s.library.put(saved, s, "api-"+randomText(12), resolve.LibraryRevision(document), document)
	if saved.status >= 400 {
		var problem map[string]any
		_ = json.Unmarshal(saved.body.Bytes(), &problem)
		writeJSON(w, saved.status, problem)
		return
	}
	audit(map[string]any{"event": "library_item_" + map[string]string{"POST": "added", "PATCH": "changed", "DELETE": "removed"}[r.Method], "kind": kind, "id": id, "client": s.clientIP(r)})
	if r.Method == "DELETE" {
		w.WriteHeader(204)
		return
	}
	document, list, ok = s.libraryList(w, kind)
	if !ok {
		return
	}
	if at := findRecord(list, id); at >= 0 {
		writeJSON(w, status, libraryItem{kind, resolve.LibraryRevision(document), list[at]})
		return
	}
	fail(w, 409, "library_item_invalid", "Someone else changed the library at the same time. Read the item again.")
}
