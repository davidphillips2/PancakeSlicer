package main

import (
	"context"
	"encoding/json"
	"fmt"
	"io"
	"net/http"
	"net/url"
	"strings"
)

type octoprintDriver struct{ baseDriver }

func (octoprintDriver) capabilities() printerCapabilities {
	return printerCapabilities{label: "OctoPrint", hostType: "octoprint", output: "gcode", needsSecret: true}
}

func (octoprintDriver) test(ctx context.Context, p *PrinterConfig, secret string) PrinterTest {
	_, _, result := testHTTP(ctx, p, secret, "/api/version")
	return result
}

func (octoprintDriver) send(ctx context.Context, u *upload) (string, error) {
	h, base, err := httpSession(ctx, u.printer, u.secret)
	if err != nil {
		return "", err
	}
	if err := h.preflight(ctx, base.JoinPath("/api/version").String()); err != nil {
		return "", err
	}
	resp, err := h.upload(u, func(body io.Reader) (*http.Request, error) {
		return multipartUpload(ctx, base.JoinPath("api/files/local").String(), "file", u.filename, u.size, body, [][2]string{{"print", fmt.Sprint(u.start)}})
	})
	if err != nil {
		return "", err
	}
	defer resp.Body.Close()
	if u.start {
		var reply struct {
			Printing *bool `json:"effectivePrint"`
		}
		raw, _ := io.ReadAll(io.LimitReader(resp.Body, 64<<10))
		if decodeLoose(raw, &reply) == nil && reply.Printing != nil && !*reply.Printing {
			return "", &connError{"refused", u.placed() + ", but OctoPrint didn't start it. Check that its printer is connected and idle."}
		}
	}
	return u.done(), nil
}

func (octoprintDriver) status(ctx context.Context, mon *monitor, secret string) error {
	return pollHTTP(ctx, mon, secret, statusOctoprint)
}

func statusOctoprint(ctx context.Context, h *hostSession, base *url.URL) (PrinterStatus, error) {
	st := PrinterStatus{Online: true}
	var job struct {
		Job struct {
			File struct {
				Name string `json:"name"`
			} `json:"file"`
		} `json:"job"`
		Progress struct {
			Completion *float64 `json:"completion"`
			Left       *int     `json:"printTimeLeft"`
		} `json:"progress"`
		State string `json:"state"`
	}
	if _, err := h.call(ctx, "GET", base.JoinPath("/api/job").String(), nil, &job); err != nil {
		return st, err
	}
	st.Detail, st.File = job.State, job.Job.File.Name
	switch word := strings.ToLower(job.State); {
	case word == "":
		st.State = "busy"
	case strings.HasPrefix(word, "printing"), strings.HasPrefix(word, "starting"), strings.HasPrefix(word, "sending"):
		st.State = "printing"
	case strings.HasPrefix(word, "paus"), word == "resuming":
		st.State = "paused"
	case word == "operational":
		st.State = "idle"
	case word == "cancelling", word == "finishing", strings.HasPrefix(word, "transferring"):
		st.State = "busy"
	case strings.Contains(word, "error"):
		st.State = "failed"
	default:
		st.State = "offline"
	}
	if job.Progress.Completion != nil && (st.State == "printing" || st.State == "paused") {
		st.Progress = ptr(*job.Progress.Completion / 100)
		st.Remaining = job.Progress.Left
	}
	var printer struct {
		Temperature map[string]struct {
			Actual *float64 `json:"actual"`
			Target *float64 `json:"target"`
		} `json:"temperature"`
	}
	if _, err := h.call(ctx, "GET", base.JoinPath("/api/printer").String(), nil, &printer); err == nil {
		for key, into := range map[string]**Temp{"tool0": &st.Nozzle, "bed": &st.Bed} {
			if t, ok := printer.Temperature[key]; ok && t.Actual != nil {
				*into = &Temp{*t.Actual, deref(t.Target)}
			}
		}
	}
	return st, nil
}

func (octoprintDriver) control(ctx context.Context, _ *Server, p *PrinterConfig, secret, action string) (*commandResult, error) {
	h, base, err := httpSession(ctx, p, secret)
	if err != nil {
		return nil, err
	}
	command := map[string]any{"command": "cancel"}
	if action != "stop" {
		command = map[string]any{"command": "pause", "action": action}
	}
	body, _ := json.Marshal(command)
	_, err = h.call(ctx, "POST", base.JoinPath("/api/job").String(), body, nil)
	return nil, err
}

func (octoprintDriver) controlDevice(ctx context.Context, _ *Server, p *PrinterConfig, secret string, in bambuControlRequest, _ PrinterStatus) (*commandResult, error) {
	if _, err := heaterGcode(in); err != nil {
		return nil, err
	}
	h, base, err := httpSession(ctx, p, secret)
	if err != nil {
		return nil, err
	}
	body := map[string]any{"command": "target", "target": *in.Value}
	endpoint := "api/printer/bed"
	if in.Control == "nozzle" {
		endpoint = "api/printer/tool"
		body = map[string]any{"command": "target", "targets": map[string]int{"tool0": *in.Value}}
	}
	raw, _ := json.Marshal(body)
	_, err = h.call(ctx, "POST", base.JoinPath(endpoint).String(), raw, nil)
	return nil, err
}

func (octoprintDriver) cameras(ctx context.Context, p *PrinterConfig) (cameraList, error) {
	secret, err := p.secret()
	if err != nil {
		return nil, err
	}
	h, base, err := httpSession(ctx, p, secret)
	if err != nil {
		return nil, err
	}
	var response struct {
		Webcam struct {
			Stream   string `json:"streamUrl"`
			Snapshot string `json:"snapshotUrl"`
		} `json:"webcam"`
	}
	if _, err = h.call(ctx, "GET", base.JoinPath("api/settings").String(), nil, &response); err != nil {
		return nil, err
	}
	list := cameraList{}
	list.addHTTP(ctx, p, base, "Webcam", cmpOr(response.Webcam.Stream, response.Webcam.Snapshot))
	return list, nil
}
