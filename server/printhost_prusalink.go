package main

import (
	"context"
	"errors"
	"fmt"
	"io"
	"net/http"
	"net/url"
	"strings"
	"time"
)

type prusalinkDriver struct{ baseDriver }

func (prusalinkDriver) capabilities() printerCapabilities {
	return printerCapabilities{label: "PrusaLink", hostType: "prusalink", output: "gcode", needsSecret: true, login: true}
}

func (d prusalinkDriver) validate(p *PrinterConfig, resources, _ string) error {
	if err := d.baseDriver.validate(p, resources, ""); err != nil {
		return err
	}
	if p.Auth == "" {
		p.Auth = "apikey"
	}
	if p.Auth != "apikey" && p.Auth != "digest" {
		return errors.New("Auth needs to be apikey or digest.")
	}
	if p.Auth == "digest" && p.Username == "" {
		return errors.New("HTTP Digest login needs a username!")
	}
	return nil
}

func (prusalinkDriver) test(ctx context.Context, p *PrinterConfig, secret string) PrinterTest {
	_, _, result := testHTTP(ctx, p, secret, "/api/version")
	return result
}

func (prusalinkDriver) send(ctx context.Context, u *upload) (string, error) {
	h, base, err := httpSession(ctx, u.printer, u.secret)
	if err != nil {
		return "", err
	}
	if err := h.preflight(ctx, base.JoinPath("/api/version").String()); err != nil {
		return "", err
	}
	storage := u.printer.Storage
	if storage == "" {
		if storage, err = prusaLinkStorage(ctx, h, base); err != nil {
			return "", err
		}
	}
	resp, err := h.upload(u, func(body io.Reader) (*http.Request, error) {
		req, err := http.NewRequestWithContext(ctx, "PUT", base.JoinPath("api/v1/files", storage, u.filename).String(), body)
		if err != nil {
			return nil, err
		}
		req.ContentLength = u.size
		req.Header.Set("Content-Type", "text/x.gcode")
		req.Header.Set("Overwrite", "?1")
		if u.start {
			req.Header.Set("Print-After-Upload", "?1")
		}
		return req, nil
	})
	if err != nil {
		return "", err
	}
	resp.Body.Close()
	return u.done(), nil
}

func prusaLinkStorage(ctx context.Context, h *hostSession, base *url.URL) (string, error) {
	ctx, cancel := context.WithTimeout(ctx, 15*time.Second)
	defer cancel()
	var reply struct {
		Storages []struct {
			Path      string `json:"path"`
			Available bool   `json:"available"`
			ReadOnly  bool   `json:"read_only"`
		} `json:"storage_list"`
	}
	code, err := h.call(ctx, "GET", base.JoinPath("api/v1/storage").String(), nil, &reply)
	if code == 404 {
		return "usb", nil
	}
	if err != nil {
		return "", err
	}
	fallback := ""
	for _, s := range reply.Storages {
		name := strings.Trim(s.Path, "/")
		if name == "" || s.ReadOnly {
			continue
		}
		if s.Available {
			return name, nil
		}
		if fallback == "" {
			fallback = name
		}
	}
	return cmpOr(fallback, "usb"), nil
}

func (prusalinkDriver) status(ctx context.Context, mon *monitor, secret string) error {
	return pollHTTP(ctx, mon, secret, statusPrusalink)
}

func statusPrusalink(ctx context.Context, h *hostSession, base *url.URL) (PrinterStatus, error) {
	st := PrinterStatus{Online: true}
	var status struct {
		Job *struct {
			ID        int      `json:"id"`
			Progress  *float64 `json:"progress"`
			Remaining *int     `json:"time_remaining"`
		} `json:"job"`
		Printer struct {
			State        string   `json:"state"`
			Nozzle       *float64 `json:"temp_nozzle"`
			NozzleTarget *float64 `json:"target_nozzle"`
			Bed          *float64 `json:"temp_bed"`
			BedTarget    *float64 `json:"target_bed"`
			Speed        *int     `json:"speed"`
			Flow         *int     `json:"flow"`
		} `json:"printer"`
	}
	if _, err := h.call(ctx, "GET", base.JoinPath("/api/v1/status").String(), nil, &status); err != nil {
		return st, err
	}
	pr := status.Printer
	st.Detail = pr.State
	st.SpeedPercent, st.FlowPercent = pr.Speed, pr.Flow
	st.State = map[string]string{"IDLE": "idle", "READY": "idle", "PRINTING": "printing", "PAUSED": "paused", "FINISHED": "finished", "STOPPED": "idle", "ERROR": "failed", "ATTENTION": "failed", "BUSY": "busy"}[pr.State]
	if pr.Nozzle != nil {
		st.Nozzle = &Temp{*pr.Nozzle, deref(pr.NozzleTarget)}
	}
	if pr.Bed != nil {
		st.Bed = &Temp{*pr.Bed, deref(pr.BedTarget)}
	}
	if j := status.Job; j != nil {
		if j.Progress != nil {
			st.Progress = ptr(*j.Progress / 100)
		}
		st.Remaining = j.Remaining
		var job struct {
			File struct {
				Name string `json:"display_name"`
			} `json:"file"`
		}
		if _, err := h.call(ctx, "GET", base.JoinPath("/api/v1/job").String(), nil, &job); err == nil {
			st.File = job.File.Name
		}
	}
	if st.State == "" {
		st.State = "busy"
	}
	return st, nil
}

func (prusalinkDriver) control(ctx context.Context, _ *Server, p *PrinterConfig, secret, action string) (*commandResult, error) {
	h, base, err := httpSession(ctx, p, secret)
	if err != nil {
		return nil, err
	}
	var status struct {
		Job *struct {
			ID int `json:"id"`
		} `json:"job"`
	}
	if _, err = h.call(ctx, "GET", base.JoinPath("/api/v1/status").String(), nil, &status); err != nil {
		return nil, err
	}
	if status.Job == nil {
		return nil, errors.New("Nothing's printing on the printer right now.")
	}
	job := base.JoinPath("/api/v1/job", fmt.Sprint(status.Job.ID))
	if action == "stop" {
		_, err = h.call(ctx, "DELETE", job.String(), nil, nil)
	} else {
		_, err = h.call(ctx, "PUT", job.JoinPath(action).String(), nil, nil)
	}
	return nil, err
}
