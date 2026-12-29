package main

import (
	"archive/zip"
	"errors"
	"fmt"
	"io"
	"net/http"
	"net/url"
	"path"
	"strings"
	"time"
)

type deviceJob struct {
	ID        string    `json:"id"`
	Plate     int       `json:"plate"`
	SentAt    time.Time `json:"sent_at"`
	Thumbnail string    `json:"thumbnail,omitempty"`
}

func (s *Server) deviceJob(st PrinterStatus) *deviceJob {
	h := s.sends.history
	if h == nil || st.File == "" {
		return nil
	}
	stem := func(name string) string {
		return strings.TrimSuffix(strings.TrimSuffix(path.Base(name), ".3mf"), ".gcode")
	}
	h.mu.Lock()
	defer h.mu.Unlock()
	for i := len(h.list) - 1; i >= 0; i-- {
		t := h.list[i]
		if t.Printer != st.Printer || !t.Start || t.State != TransferDone || stem(t.Filename) != stem(st.File) {
			continue
		}
		if sum := s.sends.archive.summary(t.Print); sum != nil {
			return &deviceJob{ID: t.Job, Plate: sum.Plate, SentAt: t.Started, Thumbnail: sum.Thumbnail}
		}
		j := s.jobs.Get(t.Job)
		if j == nil {
			return nil
		}
		plate := j.Request.PlateIndex
		if plate < 1 {
			plate = 1
		}
		job := &deviceJob{ID: t.Job, Plate: plate, SentAt: t.Started}
		if j.Request.Output == "gcode.3mf" {
			job.Thumbnail = "/api/printer-connections/" + url.PathEscape(st.Printer) + "/job-thumbnail"
		}
		return job
	}
	return nil
}
func (s *Server) printerJobThumbnail(w http.ResponseWriter, r *http.Request) {
	st, ok := s.sends.hub.current(r.PathValue("printer"))
	if !ok {
		fail(w, 404, "no_active_print_job")
		return
	}
	job := s.deviceJob(st)
	if job == nil {
		fail(w, 404, "print_wasnt_started_server")
		return
	}
	j := s.jobs.Get(job.ID)
	if j == nil {
		fail(w, 404, "job_has_expired")
		return
	}
	z, err := zip.OpenReader(j.OutputPath("gcode.3mf"))
	if err != nil {
		fail(w, 404, "no_thumbnail_available_job")
		return
	}
	defer z.Close()
	want := fmt.Sprintf("Metadata/plate_%d.png", job.Plate)
	for _, file := range z.File {
		if file.Name != want || file.UncompressedSize64 > 4<<20 {
			continue
		}
		reader, err := file.Open()
		if err != nil {
			break
		}
		defer reader.Close()
		w.Header().Set("Content-Type", "image/png")
		w.Header().Set("Cache-Control", "no-store")
		io.Copy(w, io.LimitReader(reader, 4<<20))
		return
	}
	fail(w, 404, "no_thumbnail_available_job")
}

func heaterGcode(in bambuControlRequest) (string, error) {
	if in.Value == nil || in.Control != "nozzle" && in.Control != "bed" {
		return "", errors.New("This connection only supports nozzle and bed temperatures.")
	}
	maxTemp, gcode := 120, "M140"
	if in.Control == "nozzle" {
		maxTemp, gcode = 300, "M104"
	}
	if *in.Value < 0 || *in.Value > maxTemp {
		return "", fmt.Errorf("%d °C is outside the supported range (0–%d °C).", *in.Value, maxTemp)
	}
	return fmt.Sprintf("%s S%d", gcode, *in.Value), nil
}
