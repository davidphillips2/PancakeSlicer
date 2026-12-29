package main

import (
	"archive/zip"
	"context"
	"encoding/json"
	"encoding/xml"
	"fmt"
	"io"
	"log"
	"net/http"
	"regexp"
	"slices"
	"strconv"
	"strings"
	"time"
)

type PrintObject struct {
	ID   string `json:"id"`
	Name string `json:"name,omitempty"`
}

const bambuSkipLimit = 64

var klipperObjectName = regexp.MustCompile(`^[\p{L}\p{M}\p{N}_.()+-]{1,256}$`)

func readPlateObjects(path string, plate int) ([]PrintObject, error) {
	z, err := zip.OpenReader(path)
	if err != nil {
		return nil, err
	}
	defer z.Close()
	r, err := z.Open("Metadata/slice_info.config")
	if err != nil {
		return nil, err
	}
	defer r.Close()
	var config struct {
		Plates []struct {
			Metadata []struct {
				Key   string `xml:"key,attr"`
				Value string `xml:"value,attr"`
			} `xml:"metadata"`
			Objects []struct {
				ID   int    `xml:"identify_id,attr"`
				Name string `xml:"name,attr"`
			} `xml:"object"`
		} `xml:"plate"`
	}
	if err := xml.NewDecoder(io.LimitReader(r, 4<<20)).Decode(&config); err != nil {
		return nil, err
	}
	for _, p := range config.Plates {
		meta := map[string]string{}
		for _, row := range p.Metadata {
			meta[row.Key] = row.Value
		}
		if len(config.Plates) > 1 && meta["index"] != strconv.Itoa(plate) {
			continue
		}
		if meta["label_object_enabled"] != "true" || len(p.Objects) > bambuSkipLimit {
			return nil, nil
		}
		var out []PrintObject
		for _, o := range p.Objects {
			if o.ID > 0 {
				out = append(out, PrintObject{ID: strconv.Itoa(o.ID), Name: strings.TrimSpace(o.Name)})
			}
		}
		return out, nil
	}
	return nil, nil
}

func (j *Job) plateObjects(plate int) []PrintObject {
	if j.Request.Output != "gcode.3mf" {
		return nil
	}
	j.objectsOnce.Do(func() {
		var err error
		if j.objects, err = readPlateObjects(j.OutputPath("gcode.3mf"), plate); err != nil {
			log.Printf("job %s: couldn't read its object list: %v", j.ID, err)
		}
	})
	return j.objects
}

func (st PrinterStatus) inPrint() bool { return st.State == "printing" || st.State == "paused" }

func (s *Server) withJob(st PrinterStatus) PrinterStatus {
	st.Job = s.deviceJob(st)
	if st.Objects != nil || st.cannotSkip || !st.inPrint() {
		return st
	}
	if st.Job != nil {
		if j := s.jobs.Get(st.Job.ID); j != nil {
			st.Objects = slices.Clone(j.plateObjects(st.Job.Plate))
		}
	}
	for _, id := range st.SkippedObjects {
		if !slices.ContainsFunc(st.Objects, func(o PrintObject) bool { return o.ID == id }) {
			st.Objects = append(st.Objects, PrintObject{ID: id})
		}
	}
	return st
}

func (st *PrinterStatus) applyMoonrakerObjects(raw json.RawMessage) {
	var report struct {
		Objects []struct {
			Name string `json:"name"`
		} `json:"objects"`
		Excluded []string `json:"excluded_objects"`
		Current  string   `json:"current_object"`
	}
	if !st.inPrint() || len(raw) == 0 || decodeLoose(raw, &report) != nil {
		return
	}
	for _, o := range report.Objects {
		if o.Name != "" {
			st.Objects = append(st.Objects, PrintObject{ID: o.Name, Name: o.Name})
		}
	}
	st.SkippedObjects = report.Excluded
	st.CurrentObject = report.Current
}

func (st PrinterStatus) skipped(ids []string) bool {
	return !slices.ContainsFunc(ids, func(id string) bool { return !slices.Contains(st.SkippedObjects, id) })
}

func (st PrinterStatus) chooseObjects(asked []string) ([]string, string) {
	chosen, left := []string{}, 0
	for _, o := range st.Objects {
		switch {
		case st.skipped([]string{o.ID}):
		case slices.Contains(asked, o.ID):
			chosen = append(chosen, o.ID)
		default:
			left++
		}
	}
	for _, id := range asked {
		if !slices.ContainsFunc(st.Objects, func(o PrintObject) bool { return o.ID == id }) {
			return nil, "skip_object_unknown"
		}
	}
	if left == 0 && len(chosen) > 0 {
		return nil, "skip_every_object"
	}
	return chosen, ""
}

func bambuSkipCommand(ids []string) (map[string]any, error) {
	list := []int{}
	for _, id := range ids {
		n, err := strconv.Atoi(id)
		if err != nil || n <= 0 {
			return nil, fmt.Errorf("Object ID %q needs to be a number.", id)
		}
		list = append(list, n)
	}
	return map[string]any{"command": "skip_objects", "obj_list": list}, nil
}

func moonrakerSkipScript(names []string) (string, error) {
	lines := []string{}
	for _, name := range names {
		if !klipperObjectName.MatchString(name) {
			return "", fmt.Errorf("Object name %q has characters G-code won't accept.", name)
		}
		lines = append(lines, "EXCLUDE_OBJECT NAME="+name)
	}
	return strings.Join(lines, "\n"), nil
}

func (s *Server) skipObjects(w http.ResponseWriter, r *http.Request) {
	p := s.sends.printer(r.PathValue("printer"))
	if p == nil || !p.capabilities().skipObjects {
		s.noPrinter(w, r.PathValue("printer"), "printer_cant_skip_objects")
		return
	}
	var in struct {
		Objects []string `json:"objects"`
	}
	if err := json.NewDecoder(http.MaxBytesReader(w, r.Body, 64<<10)).Decode(&in); err != nil || len(in.Objects) == 0 {
		fail(w, 400, "expected_objects_skip")
		return
	}
	if ok, retry := s.sends.allowBurst("device "+s.clientIP(r), deviceBurst, deviceRate); !ok {
		w.Header().Set("Retry-After", fmt.Sprint(min(retry, 86400)))
		fail(w, 429, "slow_down_too_many")
		return
	}
	ctx, cancel := context.WithTimeout(r.Context(), 20*time.Second)
	defer cancel()
	release := s.sends.hub.subscribe()
	defer release()
	status, ok := s.sends.hub.watched(ctx, p.Printer, controlWait/2, func(st PrinterStatus) bool { return st.Online })
	if !ok || !status.Online {
		fail(w, 409, "hang_second_waiting_live")
		return
	}
	status = s.withJob(status)
	if !status.inPrint() {
		fail(w, 409, "skip_needs_active_print")
		return
	}
	ids, problem := status.chooseObjects(in.Objects)
	if problem != "" {
		fail(w, 422, problem)
		return
	}
	if len(ids) == 0 {
		writeJSON(w, 200, commandResult{State: CommandConfirmed})
		return
	}
	secret, err := p.secret()
	if err != nil {
		fail(w, 409, "bambu_controls_conflict", err.Error())
		return
	}
	result, err := p.driver().skip(ctx, s, p, secret, ids)
	if err != nil {
		fail(w, 422, "bambu_controls_unprocessable", err.Error())
		return
	}
	audit(map[string]any{"event": "printer_skip_objects", "printer": p.Printer, "kind": p.Kind, "objects": ids, "client": s.clientIP(r), "state": result.State, "error": result.Error})
	writeJSON(w, result.status(), result)
}
