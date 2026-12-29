package cli

import (
	"cmp"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"mime"
	"mime/multipart"
	"net/http"
	"net/url"
	"os"
	"path/filepath"
	"slices"
	"strconv"
	"strings"
	"sync"
	"time"
)

func (c *call) printer(query string) (Connection, error) {
	conn, err := c.Connection(query)
	if err != nil {
		return Connection{}, err
	}
	if conn == nil {
		names := []string{}
		list, _ := c.Connections()
		for _, one := range list {
			names = append(names, cmp.Or(one.Name, one.Printer))
		}
		hint := cmp.Or(DidYouMean(Closest(query, names, 5)), "; run printers connections to see what's saved")
		return Connection{}, &Error{Exit: ExitNotFound, Code: "printer_unknown", Message: fmt.Sprintf("there's no printer connection called %q%s", query, hint)}
	}
	if conn.Printer == "" {
		conn.Printer = "unassigned:" + conn.ID
	}
	return *conn, nil
}

func (c *call) onPrinter(run func(id, base string) error) error {
	conn, err := c.printer(c.args[0])
	if err != nil {
		return err
	}
	return run(conn.Printer, "/api/v1/printer-connections/"+esc(conn.Printer))
}

func (c *call) act(action string, body func() (any, error)) error {
	return c.onPrinter(func(_, base string) error {
		payload, err := body()
		if err != nil {
			return err
		}
		return c.show("POST", base+"/"+action, payload)
	})
}

func (c *call) connect(test bool) error {
	raw, err := c.readData(c.str("data"))
	if err != nil {
		return err
	}
	body := map[string]any{}
	if raw != nil && (json.Unmarshal(raw, &body) != nil || body == nil) {
		return usage("--data needs a JSON object")
	}
	for flag, key := range map[string]string{"kind": "kind", "name": "name", "host": "host", "serial": "serial", "access-code": "access_code", "model": "model", "host-url": "url", "auth": "auth", "username": "username", "slug": "slug", "key": "key", "web-ui": "web_ui"} {
		if c.has(flag) {
			body[key] = c.str(flag)
		}
	}
	if body["kind"] == nil {
		return usage("pick the connection type with --kind: bambu-lan, moonraker, octoprint, prusalink, duet, flashforge, creality, elegoolink, repetier or bambu-connect")
	}
	if test {
		return c.show("POST", "/api/v1/printer-connections/test", body)
	}
	id := c.args[0]
	var printers struct {
		Library map[string]struct {
			Name string `json:"name"`
		} `json:"library"`
	}
	if _, err := c.Do("GET", "/api/v1/printers", nil, nil, &printers); err != nil {
		return err
	}
	if _, ok := printers.Library[id]; !ok {
		names := []string{}
		found := ""
		for key, p := range printers.Library {
			names = append(names, p.Name)
			if strings.EqualFold(p.Name, id) {
				found = key
			}
		}
		if found == "" {
			slices.Sort(names)
			return usage("there's no printer called %q in the library; it has %s", id, cmp.Or(strings.Join(names, ", "), "none yet"))
		}
		id = found
	}
	if body["name"] == nil {
		body["name"] = printers.Library[id].Name
	}
	return c.show("PUT", "/api/v1/printer-connections/"+esc(id), body)
}

type printerState struct {
	Online    bool     `json:"online"`
	State     string   `json:"state"`
	Progress  *float64 `json:"progress"`
	Remaining *int     `json:"remaining_s"`
	Layer     *int     `json:"layer"`
	Layers    *int     `json:"layers"`
}

func (c *call) waitPrinter() error {
	return c.onPrinter(func(id, _ string) error {
		last, misses := "", 0
		for {
			var raw json.RawMessage
			var st printerState
			_, err := c.Do("GET", "/api/v1/printers/"+esc(id)+"/status", nil, nil, &raw)
			var e *Error
			switch {
			case errors.As(err, &e) && e.Exit == ExitUnreachable && e.Status == 0 && misses < 10:
				misses++
			case err != nil:
				return err
			default:
				misses = 0
				if err := json.Unmarshal(raw, &st); err != nil {
					return err
				}
				if st.Online && !slices.Contains([]string{"printing", "paused", "busy", "connecting"}, st.State) {
					c.view(raw, "|printer")
					if st.State == "failed" || st.State == "error" {
						return &Error{Exit: ExitFailed, Code: "print_failed", Message: "the print failed"}
					}
					return nil
				}
				now := cmp.Or(st.State, "offline")
				if st.Progress != nil {
					now += fmt.Sprintf(" %.0f%%", *st.Progress)
				}
				if now != last {
					c.note("%s", now)
					last = now
				}
			}
			select {
			case <-c.Ctx.Done():
				return &Error{Exit: ExitTimeout, Code: "timeout", Message: "the printer was still " + cmp.Or(st.State, "offline") + " after --timeout"}
			case <-time.After(5 * time.Second):
			}
		}
	})
}

func (c *call) fleet() error {
	var raw json.RawMessage
	_, err := c.Do("GET", "/api/v1/fleet/summary", nil, nil, &raw)
	var e *Error
	if err == nil {
		c.view(raw, "printers|printer|name state progress_pct remaining_s nozzle.actual bed.actual file")
		return nil
	}
	if !errors.As(err, &e) || e.Status != 404 {
		return err
	}
	list, err := c.Connections()
	if err != nil {
		return err
	}
	list = slices.DeleteFunc(list, func(conn Connection) bool { return conn.Printer == "" })
	printers := make([]map[string]any, len(list))
	var queue struct {
		Items []json.RawMessage `json:"items"`
		Next  map[string]string `json:"next"`
	}
	var queueErr error
	var wg sync.WaitGroup
	wg.Add(1)
	go func() {
		defer wg.Done()
		_, queueErr = c.Do("GET", "/api/v1/print-queue", nil, nil, &queue)
	}()
	for i, conn := range list {
		wg.Add(1)
		go func() {
			defer wg.Done()
			row := map[string]any{}
			if _, err := c.Do("GET", "/api/v1/printers/"+esc(conn.Printer)+"/status", nil, nil, &row); err != nil {
				row = map[string]any{"online": false, "state": "unknown", "error": err.Error()}
			}
			for _, key := range []string{"objects", "macros", "controls", "options", "ams_settings", "fans"} {
				delete(row, key)
			}
			row["printer"], row["name"], row["kind"] = conn.Printer, conn.Name, conn.Kind
			row["ready"] = row["online"] == true && !slices.Contains([]any{"printing", "paused", "busy", "connecting", "error", "unknown"}, row["state"])
			printers[i] = row
		}()
	}
	wg.Wait()
	ready, printing := 0, 0
	for _, row := range printers {
		if row["ready"] == true {
			ready++
		}
		if row["state"] == "printing" {
			printing++
		}
		if next := queue.Next[fmt.Sprint(row["printer"])]; next != "" {
			row["next_in_queue"] = next
		}
	}
	out := map[string]any{"printers": printers, "total": len(list), "ready": ready, "printing": printing}
	if queueErr == nil {
		out["queued"] = len(queue.Items)
	}
	if raw, err = json.Marshal(out); err == nil {
		c.view(raw, "printers|printer|name state progress remaining_s nozzle.actual bed.actual file")
	}
	return err
}

func (c *call) missing(err error, what string) error {
	var e *Error
	if errors.As(err, &e) && e.Status == 404 && strings.Contains(e.Message, "Unknown API endpoint") {
		return &Error{Exit: ExitFailed, Status: 404, Code: "server_too_old", Message: "this server is too old for " + what + "; update it"}
	}
	return err
}

func (c *call) gcode() error {
	return c.onPrinter(func(_, base string) error {
		lines := c.args[1:]
		if len(lines) == 1 && (lines[0] == "-" || strings.HasPrefix(lines[0], "@")) {
			var raw []byte
			var err error
			if lines[0] == "-" {
				raw, err = io.ReadAll(io.LimitReader(c.in, 1<<20))
			} else {
				raw, err = os.ReadFile(lines[0][1:])
			}
			if err != nil {
				return err
			}
			lines = strings.Split(strings.TrimSpace(string(raw)), "\n")
		}
		body := map[string]any{"gcode": strings.Join(lines, "\n")}
		if c.on("force") {
			body["force"] = true
		}
		if c.has("wait-s") {
			body["wait_s"] = c.num("wait-s")
		}
		return c.missing(c.show("POST", base+"/gcode", body), "raw G-code")
	})
}

func (c *call) device() (any, error) {
	control, text := c.args[1], strings.ToLower(c.args[2])
	value, err := strconv.Atoi(text)
	if on := map[string]int{"on": 1, "true": 1, "off": 0, "false": 0}; err != nil {
		n, ok := on[text]
		if !ok {
			return nil, usage("the value needs to be a whole number, on or off")
		}
		value = n
	}
	body := map[string]any{"control": control, "value": value}
	for _, key := range []string{"fan", "option"} {
		if v := c.str(key); v != "" {
			body[key] = v
		}
	}
	if c.has("extruder") {
		body["extruder"] = c.num("extruder")
	}
	return body, nil
}

func (c *call) tray() (any, error) {
	body := map[string]any{"slot": c.args[1]}
	for flag, key := range map[string]string{"colour": "colour", "color": "colour", "filament": "filament", "type": "type", "filament-id": "tray_info_idx"} {
		if v := c.str(flag); v != "" {
			body[key] = v
		}
	}
	for flag, key := range map[string]string{"nozzle-min": "nozzle_temp_min", "nozzle-max": "nozzle_temp_max"} {
		if c.has(flag) {
			body[key] = c.num(flag)
		}
	}
	if body["colour"] == nil {
		return nil, usage("printers tray needs --colour #RRGGBB")
	}
	return body, nil
}

func (c *call) slot() error {
	return c.onPrinter(func(id, _ string) error {
		path := "/api/v1/printer-slots/" + esc(id) + "/" + esc(c.args[1])
		if c.on("clear") {
			return c.show("DELETE", path, nil)
		}
		if len(c.args) != 3 {
			return usage("printers slot SAVED SLOT FILAMENT, or --clear")
		}
		return c.show("PUT", path, map[string]string{"filament": c.args[2]})
	})
}

func (c *call) camera() error {
	name := c.str("o")
	if name == "" {
		return usage("printers camera needs -o FILE")
	}
	return c.onPrinter(func(_, base string) error {
		id := ""
		if len(c.args) > 1 {
			id = c.args[1]
		} else {
			var list struct {
				Cameras []struct {
					ID string `json:"id"`
				} `json:"cameras"`
			}
			if _, err := c.Do("GET", base+"/camera", nil, nil, &list); err != nil {
				return err
			}
			if len(list.Cameras) == 0 {
				return &Error{Exit: ExitNotFound, Code: "no_camera", Message: "this printer has no camera"}
			}
			id = list.Cameras[0].ID
		}
		if err := c.snapshot(base+"/camera/"+esc(id), name); err != nil {
			return err
		}
		c.saved(name, nil)
		return nil
	})
}

func (c *call) snapshot(path, name string) error {
	resp, err := c.Open("GET", path, nil, nil)
	if err != nil {
		return err
	}
	defer resp.Body.Close()
	read := func(w io.Writer) error {
		media, params, _ := mime.ParseMediaType(resp.Header.Get("Content-Type"))
		if strings.HasPrefix(media, "multipart/") {
			part, err := multipart.NewReader(resp.Body, params["boundary"]).NextPart()
			if err != nil {
				return err
			}
			_, err = io.Copy(w, io.LimitReader(part, 32<<20))
			return err
		}
		if strings.HasPrefix(media, "image/") {
			_, err := io.Copy(w, resp.Body)
			return err
		}
		timer := time.AfterFunc(time.Duration(max(c.num("seconds"), 5*boolInt(!c.has("seconds"))))*time.Second, func() { resp.Body.Close() })
		_, err := io.Copy(w, resp.Body)
		if !timer.Stop() {
			return nil
		}
		return err
	}
	if name == "-" {
		return read(c.out)
	}
	f, err := os.CreateTemp(filepath.Dir(name), ".pancake-output-*")
	if err != nil {
		return err
	}
	defer os.Remove(f.Name())
	return place(f, name, read(f))
}

func boolInt(v bool) int {
	if v {
		return 1
	}
	return 0
}

func (c *call) sends() error {
	q := url.Values{}
	if len(c.args) > 0 {
		conn, err := c.printer(c.args[0])
		if err != nil {
			return err
		}
		q.Set("printer", conn.Printer)
	}
	for _, key := range []string{"offset", "limit"} {
		if c.has(key) {
			q.Set(key, c.str(key))
		}
	}
	return c.get("/printer-sends?" + q.Encode())
}

func (c *call) whoami() error {
	var health struct {
		Status         string `json:"status"`
		AccessRequired bool   `json:"access_required"`
		AccessTokens   bool   `json:"access_tokens"`
		Revision       string `json:"server_revision"`
	}
	out := map[string]any{"url": c.URL, "source": c.Source, "token": c.Token != ""}
	if _, err := c.Do("GET", "/api/healthz", nil, nil, &health); err != nil {
		return err
	}
	out["server_revision"], out["status"] = health.Revision, health.Status
	if health.AccessRequired {
		message := "this server needs a token; pass --token or run connect URL --token TOKEN"
		if c.Token != "" {
			message = "the server doesn't accept this token"
		}
		return &Error{Exit: ExitUnauthorized, Status: 401, Code: "unauthorized", Message: message}
	}
	scopes := []string{"read", "slice", "print", "admin"}
	var self map[string]any
	if _, err := c.Do("GET", "/api/v1/sessions", nil, nil, &self); err == nil && self["scopes"] != nil {
		for key, value := range self {
			if out[key] == nil || key == "token" {
				out[key] = value
			}
		}
		raw, err := json.Marshal(out)
		if err == nil {
			c.view(raw, "|url")
		}
		return err
	}
	if health.AccessTokens {
		probes := []struct {
			scope, method, path string
			body                any
		}{{"slice", "POST", "/api/v1/files/missing", map[string]any{"sha256": []string{}}},
			{"print", "POST", "/api/v1/printer-connections/-/skip", map[string]any{}}, {"admin", "GET", "/api/v1/tokens", nil}}
		allowed := make([]bool, len(probes))
		var wg sync.WaitGroup
		for i, p := range probes {
			wg.Add(1)
			go func() {
				defer wg.Done()
				_, err := c.Do(p.method, p.path, p.body, nil, nil)
				var e *Error
				allowed[i] = err == nil || errors.As(err, &e) && e.Status != http.StatusForbidden && e.Status != http.StatusUnauthorized && e.Status != 0
			}()
		}
		wg.Wait()
		scopes = []string{"read"}
		for i, p := range probes {
			if allowed[i] {
				scopes = append(scopes, p.scope)
			}
		}
	}
	out["scopes"] = scopes
	raw, err := json.Marshal(out)
	if err == nil {
		c.view(raw, "|url")
	}
	return err
}
