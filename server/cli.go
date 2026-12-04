package main

import (
	"bytes"
	"cmp"
	"context"
	"encoding/json"
	"errors"
	"flag"
	"fmt"
	"io"
	"mime"
	"mime/multipart"
	"net"
	"net/http"
	"net/url"
	"os"
	"path/filepath"
	"strconv"
	"strings"
	"time"
)

const cliHelp = `pancakeslicer COMMAND [flags]   (PANCAKE_URL, PANCAKE_TOKEN; --json prints API JSON)

  serve [flags]                         run the service
  slice FILE --printer P [--process P] [--filament F]... [--set k=v]... [-o OUT|-] [--local]
  print FILE --printer SAVED            slice and start on a saved printer
  send SLICE --printer SAVED [--no-start]
  status [--printer SAVED]              service health or live printer status
  jobs                                  list slices
  import-url URL [--name NAME]
  resolve --data JSON|@FILE             resolve a profile selection
  options                               setting definitions
  methods [--printer P] | filaments | processes
  printers [list]                       library and catalog printers
  printers connections | discover | test --data JSON|@FILE
  printers status|ams|sends|slots|cameras SAVED
  printers control SAVED pause|resume|stop
  printers device SAVED nozzle|bed|chamber|fan|speed|light VALUE [--fan F] [--extruder N]
  printers tray SAVED SLOT --colour #RRGGBB [--filament F]
  printers slot SAVED SLOT FILAMENT|--clear
  printers camera SAVED CAMERA -o FILE [--seconds N]
  printers thumbnail SAVED -o FILE
  projects list [--archived] | get ID | versions ID | version ID V
  projects seal ID | slice ID V --job SLICE
  folders
  library get | import FILE... | export --data JSON|@FILE [-o OUT]
  token create --name N --scopes read,slice,print,admin | list | revoke ID
  api METHOD PATH [--data JSON|@FILE|-] [--header "K: V"]... [-o FILE]   any endpoint in /api/v1/openapi.json`

const (
	exitFailed       = 1
	exitUsage        = 2
	exitRefused      = 3
	exitUnreachable  = 4
	exitUnauthorized = 5
	exitTimeout      = 6
)

type cliError struct {
	code int
	msg  string
}

func (e *cliError) Error() string { return e.msg }

type client struct {
	base, token string
	http        *http.Client
	ctx         context.Context
	json        bool
}
type tokenList struct {
	Tokens []Token `json:"tokens"`
}

func runCLI(args []string) int {
	var err error
	switch args[0] {
	case "slice", "print":
		err = cliSlice(args[0], args[1:])
	case "token":
		err = cliToken(args[1:])
	case "printers", "printer":
		err = cliPrinters(args[1:])
	case "projects", "project":
		err = cliProjects(args[1:])
	case "library":
		err = cliLibrary(args[1:])
	case "api":
		err = cliAPI(args[1:])
	case "send", "status", "jobs", "filaments", "processes", "methods", "options", "folders", "resolve", "import-url":
		err = cliResource(args[0], args[1:])
	case "help", "-h", "--help":
		fmt.Fprintln(os.Stdout, cliHelp)
		return 0
	default:
		err = usage("don't recognize %q—run pancakeslicer help to see what's available.", args[0])
	}
	if err == nil || errors.Is(err, flag.ErrHelp) {
		return 0
	}
	if err.Error() != "" {
		fmt.Fprintln(os.Stderr, err)
	}
	var e *cliError
	if errors.As(err, &e) {
		return e.code
	}
	return exitFailed
}

func usage(format string, a ...any) error { return &cliError{exitUsage, fmt.Sprintf(format, a...)} }

type multi []string

func (m *multi) String() string     { return strings.Join(*m, ",") }
func (m *multi) Set(v string) error { *m = append(*m, v); return nil }

func parseInterspersed(fs *flag.FlagSet, args []string) ([]string, error) {
	var positional []string
	for {
		if err := fs.Parse(args); err != nil {
			if errors.Is(err, flag.ErrHelp) {
				return nil, err
			}
			return nil, usage("")
		}
		args = fs.Args()
		if len(args) == 0 {
			return positional, nil
		}
		positional = append(positional, args[0])
		args = args[1:]
	}
}

func defaultURL() string {
	listen := os.Getenv("ORCA_WEB_LISTEN")
	if listen == "" {
		return "http://127.0.0.1:8780"
	}
	host, port, err := net.SplitHostPort(listen)
	if err != nil || port == "" {
		return "http://127.0.0.1:8780"
	}
	switch host {
	case "", "0.0.0.0", "::", "[::]":
		host = "127.0.0.1"
	}
	base := strings.Trim(os.Getenv("ORCA_WEB_BASE_PATH"), "/")
	if base != "" {
		base = "/" + base
	}
	return "http://" + net.JoinHostPort(host, port) + base
}

func newClient(asJSON bool) *client {
	base := strings.TrimRight(cmp.Or(os.Getenv("PANCAKE_URL"), defaultURL()), "/")
	transport := http.DefaultTransport.(*http.Transport).Clone()
	transport.DialContext = (&net.Dialer{Timeout: 10 * time.Second, KeepAlive: 30 * time.Second}).DialContext
	transport.TLSHandshakeTimeout = 10 * time.Second
	transport.ResponseHeaderTimeout = 2 * time.Minute
	return &client{base: base, token: os.Getenv("PANCAKE_TOKEN"), http: &http.Client{Transport: transport}, ctx: context.Background(), json: asJSON}
}

func (c *client) withTimeout(d time.Duration) context.CancelFunc {
	ctx, cancel := context.WithTimeout(context.Background(), d)
	c.ctx = ctx
	return cancel
}

func (c *client) link(path string) (string, error) {
	if !strings.HasPrefix(path, "/") || strings.HasPrefix(path, "//") || strings.HasPrefix(path, "/\\") {
		return "", fmt.Errorf("the service sent back an unexpected link %q", path)
	}
	u, err := url.Parse(c.base)
	if err != nil {
		return "", err
	}
	return u.Scheme + "://" + u.Host + path, nil
}

func outputName(name string) (string, error) {
	base := filepath.Base(name)
	if name == "" || base != name || base == "." || base == ".." || strings.ContainsAny(name, "/\\") {
		return "", fmt.Errorf("the service suggested an unsafe file name %q—pass -o to pick your own", name)
	}
	return name, nil
}

func (c *client) do(method, path string, body any, headers map[string]string, out any) (*http.Response, error) {
	var reader io.Reader
	var contentType string
	switch b := body.(type) {
	case nil:
	case rawBody:
		reader, contentType = b.Reader, b.contentType
	case io.Reader:
		reader, contentType = b, "application/octet-stream"
	default:
		raw, err := json.Marshal(b)
		if err != nil {
			return nil, err
		}
		reader, contentType = bytes.NewReader(raw), "application/json"
	}
	target := c.base + path
	if strings.HasPrefix(path, "@") {
		target = path[1:]
	}
	req, err := http.NewRequestWithContext(c.ctx, method, target, reader)
	if err != nil {
		return nil, err
	}
	if contentType != "" {
		req.Header.Set("Content-Type", contentType)
	}
	if c.token != "" {
		req.Header.Set("Authorization", "Bearer "+c.token)
	}
	for k, v := range headers {
		req.Header.Set(k, v)
	}
	resp, err := c.http.Do(req)
	if err != nil {
		if errors.Is(err, context.DeadlineExceeded) {
			return nil, &cliError{exitTimeout, "the service took too long to answer"}
		}
		return nil, &cliError{exitUnreachable, "couldn't reach " + c.base + ": " + err.Error()}
	}
	defer resp.Body.Close()
	if resp.StatusCode >= 400 {
		var p struct {
			Detail string `json:"detail"`
			Code   string `json:"code"`
		}
		raw, _ := io.ReadAll(io.LimitReader(resp.Body, 1<<20))
		json.Unmarshal(raw, &p)
		code := exitFailed
		switch {
		case resp.StatusCode == 401 || resp.StatusCode == 403:
			code = exitUnauthorized
		case strings.HasPrefix(p.Code, "printer_") || p.Code == "slot_unmatched":
			code = exitUnreachable
		case p.Code == "collision_refused" || p.Code == "could_not_curve":
			code = exitRefused
		case resp.StatusCode == 400 || resp.StatusCode == 422:
			code = exitUsage
		}
		if p.Detail == "" {
			p.Detail = strings.TrimSpace(string(raw))
		}
		return resp, &cliError{code, fmt.Sprintf("%s (%s, HTTP %d)", p.Detail, cmp.Or(p.Code, "error"), resp.StatusCode)}
	}
	if out != nil {
		if w, ok := out.(io.Writer); ok {
			_, err = io.Copy(w, resp.Body)
		} else {
			err = json.NewDecoder(resp.Body).Decode(out)
		}
	}
	return resp, err
}

func (c *client) upload(path string) (SpecFile, error) {
	f, err := os.Open(path)
	if err != nil {
		return SpecFile{}, err
	}
	defer f.Close()
	out := SpecFile{Name: filepath.Base(path)}
	_, err = c.do("POST", "/api/v1/files", f, nil, &out)
	return out, err
}

func cliProfile(name, path string) (*ProfileRef, error) {
	if path == "" {
		if name == "" {
			return nil, nil
		}
		return &ProfileRef{Name: name}, nil
	}
	if name != "" {
		return nil, usage("pick either a named profile or a profile file, not both")
	}
	f, err := os.Open(path)
	if err != nil {
		return nil, err
	}
	defer f.Close()
	profile := &ProfileRef{}
	if err := json.NewDecoder(io.LimitReader(f, 4<<20)).Decode(&profile.Inline); err != nil || profile.Inline == nil {
		return nil, usage("%s doesn't look like an Orca profile JSON object", path)
	}
	return profile, nil
}

func cliSlice(verb string, args []string) error {
	flags := flag.NewFlagSet(verb, flag.ContinueOnError)
	printer := flags.String("printer", "", "library printer or bundled printer variant")
	process := flags.String("process", "", "library or bundled process")
	printerProfile := flags.String("printer-profile", "", "inline Orca printer profile JSON file")
	processProfile := flags.String("process-profile", "", "inline Orca process profile JSON file")
	method := flags.String("method", "", "slicing method")
	output := flags.String("output", "", "gcode or gcode.3mf")
	target := flags.String("o", "", "output file, or - for stdout")
	local := flags.Bool("local", false, "run one job in this process")
	data := flags.String("data-dir", env("ORCA_WEB_DATA_DIR", "data"), "data directory for --local")
	tool := flags.String("tool", env("ORCA_WEB_TOOL", "build-nogui/tests/fff_print/nonplanar_slice_tool"), "engine binary for --local")
	resources := flags.String("resources", env("ORCA_WEB_RESOURCES", "resources"), "resource directory for --local")
	timeout := flags.Duration("timeout", time.Hour, "maximum time to wait")
	asJSON := flags.Bool("json", false, "print the API JSON")
	plate := flags.Int("plate-index", 0, "one-based 3MF plate index")
	var filaments, inlineFilaments, overrides multi
	flags.Var(&filaments, "filament", "filament id or name, repeat in slot order")
	flags.Var(&inlineFilaments, "filament-profile", "inline Orca filament profile JSON file, repeat in slot order")
	flags.Var(&overrides, "set", "override key=value")
	pos, err := parseInterspersed(flags, args)
	if err != nil {
		return err
	}
	if len(pos) != 1 || *timeout <= 0 || (*local && verb == "print") {
		return usage("%s needs one file and a positive timeout (--local only works with slice)", verb)
	}
	if verb == "print" && *printer == "" {
		return usage("print needs --printer with a saved printer ID")
	}
	spec := SliceSpec{Method: *method, Output: *output, Settings: map[string]json.RawMessage{}}
	if *plate != 0 {
		spec.PlateIndex = plate
	}
	if spec.Printer, err = cliProfile(*printer, *printerProfile); err != nil {
		return err
	}
	if spec.Printer == nil {
		return usage("pick a printer with --printer or --printer-profile")
	}
	if spec.Process, err = cliProfile(*process, *processProfile); err != nil {
		return err
	}
	if len(filaments) > 0 && len(inlineFilaments) > 0 {
		return usage("use --filament or --filament-profile, not both")
	}
	if len(filaments)+len(inlineFilaments) > 0 {
		spec.Filaments = &FilamentRefs{}
		for _, name := range filaments {
			spec.Filaments.List = append(spec.Filaments.List, ProfileRef{Name: name})
		}
		for _, path := range inlineFilaments {
			profile, err := cliProfile("", path)
			if err != nil {
				return err
			}
			spec.Filaments.List = append(spec.Filaments.List, *profile)
		}
	}
	for _, value := range overrides {
		key, text, ok := strings.Cut(value, "=")
		if !ok || key == "" {
			return usage("--set takes key=value")
		}
		spec.Settings[key], _ = json.Marshal(text)
	}
	c := newClient(*asJSON)
	defer c.withTimeout(*timeout)()
	connection := ""
	if verb == "print" {
		var list struct {
			Connections []ConnectionView `json:"connections"`
		}
		if _, err := c.do("GET", "/api/v1/printer-connections", nil, nil, &list); err != nil {
			return err
		}
		for _, conn := range list.Connections {
			if conn.Printer == *printer || conn.Name == *printer {
				connection = conn.Printer
				if *printerProfile == "" {
					spec.Printer = &ProfileRef{Name: connection}
				}
				if conn.Kind == "bambu-lan" && spec.Output == "" {
					spec.Output = "gcode.3mf"
				}
				break
			}
		}
		if connection == "" {
			return &cliError{exitUnreachable, fmt.Sprintf("there's no printer connection called %q—run pancakeslicer printers connections to see what's saved", *printer)}
		}
	}
	if *local {
		stop, err := c.startLocal(*data, *tool, *resources)
		if err != nil {
			return err
		}
		defer stop()
	}
	file, err := c.upload(pos[0])
	if err != nil {
		return err
	}
	spec.Files = []SpecFile{file}
	var view SliceView
	_, err = c.do("POST", "/api/v1/slices", spec, map[string]string{"Idempotency-Key": "cli-" + randomText(12), "Prefer": "wait=1"}, &view)
	if err != nil {
		return err
	}
	last := JobState("")
	for !view.State.Finished() {
		if view.State != last && !*asJSON {
			fmt.Fprintln(os.Stderr, view.State)
			last = view.State
		}
		self, err := c.link(view.Links["self"])
		if err != nil {
			return err
		}
		if _, err := c.do("GET", "@"+self, nil, map[string]string{"Prefer": "wait=10"}, &view); err != nil {
			return err
		}
	}
	if view.State != StateDone {
		if *asJSON {
			_ = json.NewEncoder(os.Stdout).Encode(view)
		}
		code := exitFailed
		if view.ErrorCode == "could_not_curve" || view.ErrorCode == "collision_refused" {
			code = exitRefused
		}
		return &cliError{code, fmt.Sprintf("slice %s %s: %s", view.ID, view.State, view.Error)}
	}
	if verb == "print" {
		return c.send(view.ID, connection, true)
	}
	gcode, err := c.link(view.Links["gcode"])
	if err != nil {
		return err
	}
	if *target == "-" {
		_, err := c.do("GET", "@"+gcode, nil, nil, os.Stdout)
		return err
	}
	name := *target
	if name == "" {
		if name, err = outputName(view.Filename); err != nil {
			return err
		}
	}
	if err := c.save("@"+gcode, nil, name); err != nil {
		return err
	}
	if *asJSON {
		return json.NewEncoder(os.Stdout).Encode(view)
	}
	fmt.Fprintln(os.Stderr, "done", name)
	return nil
}

func (c *client) startLocal(data, tool, resources string) (func(), error) {
	jobRoot, err := os.MkdirTemp("", "pancakeslicer-local-*")
	if err != nil {
		return nil, err
	}
	cfg := parseConfig(flag.NewFlagSet("local", flag.ContinueOnError), []string{
		"--data-dir", data, "--job-root", jobRoot, "--listen", "127.0.0.1:0",
		"--printer-network", "off", "--release-feed", "", "--tool", tool, "--resources", resources,
	})
	cfg.LocalRun, cfg.BearerToken = true, "pk_local_"+randomText(32)
	jobs, catalog, err := startService(&cfg)
	if err != nil {
		os.RemoveAll(jobRoot)
		return nil, err
	}
	listener, err := net.Listen("tcp", "127.0.0.1:0")
	if err != nil {
		jobs.Shutdown()
		os.RemoveAll(jobRoot)
		return nil, err
	}
	server := &http.Server{Handler: NewServer(cfg, jobs, catalog), ReadHeaderTimeout: 10 * time.Second}
	go server.Serve(listener)
	c.base, c.token = "http://"+listener.Addr().String(), cfg.BearerToken
	return func() { server.Close(); jobs.Shutdown(); os.RemoveAll(jobRoot) }, nil
}

func (c *client) send(id, printer string, start bool) error {
	if printer == "" {
		return usage("send needs a saved printer ID")
	}
	path := "/api/v1/slices/" + url.PathEscape(id) + "/send"
	var transfer Transfer
	if _, err := c.do("POST", path, map[string]any{"printer": printer, "start": start}, nil, &transfer); err != nil {
		return err
	}
	ticker := time.NewTicker(time.Second)
	defer ticker.Stop()
	for last := TransferState(""); ; {
		if c.json {
			if err := json.NewEncoder(os.Stdout).Encode(transfer); err != nil {
				return err
			}
		} else if transfer.State != last {
			fmt.Fprintln(os.Stderr, transfer.State, transfer.Filename)
			last = transfer.State
		}
		switch transfer.State {
		case TransferFailed, TransferCancelled:
			return &cliError{exitFailed, cmp.Or(transfer.Error, transfer.Message, string(transfer.State))}
		case TransferDone:
			return nil
		}
		select {
		case <-c.ctx.Done():
			return &cliError{exitTimeout, "printer transfer took too long"}
		case <-ticker.C:
		}
		if _, err := c.do("GET", path, nil, nil, &transfer); err != nil {
			return err
		}
	}
}

func (c *client) save(path string, body any, name string) error {
	f, err := os.CreateTemp(filepath.Dir(name), ".pancake-output-*")
	if err != nil {
		return err
	}
	defer os.Remove(f.Name())
	method := "GET"
	if body != nil {
		method = "POST"
	}
	_, err = c.do(method, path, body, nil, f)
	if err = errors.Join(err, f.Close()); err != nil {
		return err
	}
	return os.Rename(f.Name(), name)
}

func (c *client) show(method, path string, body any) error {
	_, err := c.do(method, path, body, nil, os.Stdout)
	return err
}

func readData(value string) (any, error) {
	if value == "" {
		return nil, nil
	}
	var raw []byte
	var err error
	switch {
	case value == "-":
		raw, err = io.ReadAll(io.LimitReader(os.Stdin, maxSpecBytes))
	case strings.HasPrefix(value, "@"):
		raw, err = os.ReadFile(value[1:])
	default:
		raw = []byte(value)
	}
	if err != nil {
		return nil, err
	}
	if !json.Valid(raw) {
		return nil, usage("--data needs valid JSON")
	}
	return json.RawMessage(raw), nil
}

type commonFlags struct {
	*flag.FlagSet
	json    *bool
	timeout *time.Duration
	data    *string
	output  *string
}

func newFlags(name string) commonFlags {
	fs := flag.NewFlagSet(name, flag.ContinueOnError)
	return commonFlags{fs, fs.Bool("json", false, "print the API JSON"), fs.Duration("timeout", 5*time.Minute, "maximum time to wait"),
		fs.String("data", "", "request body: JSON, @FILE or - for stdin"), fs.String("o", "", "output file")}
}

func (f commonFlags) client() (*client, context.CancelFunc, error) {
	if *f.timeout <= 0 {
		return nil, nil, usage("--timeout needs to be positive")
	}
	c := newClient(*f.json)
	return c, c.withTimeout(*f.timeout), nil
}

func esc(s string) string { return url.PathEscape(s) }

func cliResource(verb string, args []string) error {
	flags := newFlags(verb)
	printer := flags.String("printer", "", "printer id")
	noStart := flags.Bool("no-start", false, "upload without starting the print")
	name := flags.String("name", "", "file name for import-url")
	pos, err := parseInterspersed(flags.FlagSet, args)
	if err != nil {
		return err
	}
	if verb == "send" && *flags.timeout == 5*time.Minute {
		*flags.timeout = time.Hour
	}
	c, cancel, err := flags.client()
	if err != nil {
		return err
	}
	defer cancel()
	switch verb {
	case "send":
		if len(pos) != 1 {
			return usage("send needs a slice ID")
		}
		return c.send(pos[0], *printer, !*noStart)
	case "import-url":
		if len(pos) != 1 {
			return usage("import-url needs one URL")
		}
		return c.show("POST", "/api/v1/imports/url", map[string]string{"url": pos[0], "name": *name})
	case "resolve":
		body, err := readData(*flags.data)
		if err != nil || body == nil {
			return cmp.Or(err, usage("resolve needs --data"))
		}
		return c.show("POST", "/api/v1/resolve", body)
	}
	if len(pos) != 0 {
		return usage("%s doesn't take positional arguments—use flags only", verb)
	}
	paths := map[string]string{"jobs": "slices", "status": "healthz"}
	path := "/api/v1/" + cmp.Or(paths[verb], verb)
	if *printer != "" {
		switch verb {
		case "methods":
			path += "?printer=" + url.QueryEscape(*printer)
		case "status":
			path = "/api/v1/printers/" + esc(*printer) + "/status"
		default:
			return usage("--printer only works with status and methods")
		}
	}
	return c.show("GET", path, nil)
}

func cliPrinters(args []string) error {
	flags := newFlags("printers")
	fan := flags.String("fan", "", "fan name for device fan")
	extruder := flags.Int("extruder", -1, "extruder index for device nozzle")
	colour := flags.String("colour", "", "tray colour as #RRGGBB")
	filament := flags.String("filament", "", "library filament id")
	clear := flags.Bool("clear", false, "clear the slot choice")
	seconds := flags.Int("seconds", 5, "seconds of video to keep for non-MJPEG cameras")
	pos, err := parseInterspersed(flags.FlagSet, args)
	if err != nil {
		return err
	}
	c, cancel, err := flags.client()
	if err != nil {
		return err
	}
	defer cancel()
	verb := "list"
	if len(pos) > 0 {
		verb, pos = pos[0], pos[1:]
	}
	need := func(n int, form string) error {
		if len(pos) != n {
			return usage("printers %s", form)
		}
		return nil
	}
	conn := func() string { return "/api/v1/printer-connections/" + esc(pos[0]) }
	switch verb {
	case "list":
		return c.show("GET", "/api/v1/printers", nil)
	case "connections":
		return c.show("GET", "/api/v1/printer-connections", nil)
	case "discover":
		return c.show("POST", "/api/v1/printer-connections/discover", nil)
	case "test":
		body, err := readData(*flags.data)
		if err != nil || body == nil {
			return cmp.Or(err, usage("printers test --data '{\"kind\":\"bambu-lan\",\"host\":...}'"))
		}
		return c.show("POST", "/api/v1/printer-connections/test", body)
	case "status":
		if err := need(1, "status SAVED"); err != nil {
			return err
		}
		return c.show("GET", "/api/v1/printers/"+esc(pos[0])+"/status", nil)
	case "ams":
		if err := need(1, "ams SAVED"); err != nil {
			return err
		}
		return c.show("POST", conn()+"/ams", nil)
	case "cameras":
		if err := need(1, "cameras SAVED"); err != nil {
			return err
		}
		return c.show("GET", conn()+"/camera", nil)
	case "sends":
		path := "/api/v1/printer-sends"
		if len(pos) == 1 {
			path += "?printer=" + url.QueryEscape(pos[0])
		}
		return c.show("GET", path, nil)
	case "slots":
		path := "/api/v1/printer-slots"
		if len(pos) == 1 {
			path += "/" + esc(pos[0])
		}
		return c.show("GET", path, nil)
	case "control":
		if err := need(2, "control SAVED pause|resume|stop"); err != nil {
			return err
		}
		return c.show("POST", conn()+"/control", map[string]string{"action": pos[1]})
	case "device":
		if err := need(3, "device SAVED CONTROL VALUE"); err != nil {
			return err
		}
		value, err := strconv.Atoi(pos[2])
		if err != nil {
			return usage("device VALUE needs to be a whole number")
		}
		body := map[string]any{"control": pos[1], "value": value}
		if *fan != "" {
			body["fan"] = *fan
		}
		if *extruder >= 0 {
			body["extruder"] = *extruder
		}
		return c.show("POST", conn()+"/device", body)
	case "tray":
		if err := need(2, "tray SAVED SLOT --colour #RRGGBB [--filament F]"); err != nil {
			return err
		}
		return c.show("POST", conn()+"/tray", map[string]string{"slot": pos[1], "colour": *colour, "filament": *filament})
	case "slot":
		if *clear && len(pos) == 2 {
			return c.show("DELETE", "/api/v1/printer-slots/"+esc(pos[0])+"/"+esc(pos[1]), nil)
		}
		if err := need(3, "slot SAVED SLOT FILAMENT|--clear"); err != nil {
			return err
		}
		return c.show("PUT", "/api/v1/printer-slots/"+esc(pos[0])+"/"+esc(pos[1]), map[string]string{"filament": pos[2]})
	case "camera":
		if err := need(2, "camera SAVED CAMERA -o FILE"); err != nil {
			return err
		}
		if *flags.output == "" {
			return usage("printers camera needs -o FILE")
		}
		if *seconds <= 0 {
			return usage("--seconds needs to be positive")
		}
		return c.snapshot(conn()+"/camera/"+esc(pos[1]), *flags.output, time.Duration(*seconds)*time.Second)
	case "thumbnail":
		if err := need(1, "thumbnail SAVED -o FILE"); err != nil {
			return err
		}
		if *flags.output == "" {
			return usage("printers thumbnail needs -o FILE")
		}
		return c.save(conn()+"/job-thumbnail", nil, *flags.output)
	}
	return usage("don't recognize printers command %q—run pancakeslicer help.", verb)
}

func (c *client) snapshot(path, name string, seconds time.Duration) error {
	req, err := http.NewRequestWithContext(c.ctx, "GET", c.base+path, nil)
	if err != nil {
		return err
	}
	if c.token != "" {
		req.Header.Set("Authorization", "Bearer "+c.token)
	}
	resp, err := c.http.Do(req)
	if err != nil {
		return &cliError{exitUnreachable, "couldn't reach " + c.base + ": " + err.Error()}
	}
	defer resp.Body.Close()
	if resp.StatusCode != 200 {
		raw, _ := io.ReadAll(io.LimitReader(resp.Body, 4096))
		code := exitFailed
		if resp.StatusCode == 401 || resp.StatusCode == 403 {
			code = exitUnauthorized
		}
		return &cliError{code, fmt.Sprintf("camera: HTTP %d %s", resp.StatusCode, strings.TrimSpace(string(raw)))}
	}
	out, err := os.CreateTemp(filepath.Dir(name), ".pancake-output-*")
	if err != nil {
		return err
	}
	defer os.Remove(out.Name())
	media, params, _ := mime.ParseMediaType(resp.Header.Get("Content-Type"))
	if strings.HasPrefix(media, "multipart/") {
		part, err := multipart.NewReader(resp.Body, params["boundary"]).NextPart()
		if err == nil {
			_, err = io.Copy(out, io.LimitReader(part, 32<<20))
		}
		if err = errors.Join(err, out.Close()); err != nil {
			return err
		}
		return os.Rename(out.Name(), name)
	}
	timer := time.AfterFunc(seconds, func() { resp.Body.Close() })
	defer timer.Stop()
	_, err = io.Copy(out, resp.Body)
	if !timer.Stop() {
		err = nil
	}
	if err = errors.Join(err, out.Close()); err != nil {
		return err
	}
	return os.Rename(out.Name(), name)
}

func cliProjects(args []string) error {
	flags := newFlags("projects")
	archived := flags.Bool("archived", false, "include archived projects")
	job := flags.String("job", "", "finished slice id to attach")
	pos, err := parseInterspersed(flags.FlagSet, args)
	if err != nil {
		return err
	}
	c, cancel, err := flags.client()
	if err != nil {
		return err
	}
	defer cancel()
	verb := "list"
	if len(pos) > 0 {
		verb, pos = pos[0], pos[1:]
	}
	query := map[bool]string{true: "?archived=1"}[*archived]
	switch {
	case verb == "list" && len(pos) == 0:
		return c.show("GET", "/api/v1/projects"+query, nil)
	case verb == "get" && len(pos) == 1:
		return c.show("GET", "/api/v1/projects/"+esc(pos[0])+query, nil)
	case verb == "versions" && len(pos) == 1:
		return c.show("GET", "/api/v1/versions/"+esc(pos[0]), nil)
	case verb == "version" && len(pos) == 2:
		return c.show("GET", "/api/v1/versions/"+esc(pos[0])+"/"+esc(pos[1])+"/summary", nil)
	case verb == "seal" && len(pos) == 1 || verb == "slice" && len(pos) == 2 && *job != "":
		var history struct {
			Versions []projectVersion `json:"versions"`
		}
		if _, err := c.do("GET", "/api/v1/versions/"+esc(pos[0]), nil, nil, &history); err != nil {
			return err
		}
		for _, v := range history.Versions {
			if verb == "seal" {
				return c.show("POST", "/api/v1/versions/"+esc(pos[0])+"/seal", revisionBody{v.Revision})
			}
			if fmt.Sprint(v.ID) == pos[1] {
				return c.show("POST", "/api/v1/versions/"+esc(pos[0])+"/"+esc(pos[1])+"/slice", map[string]any{"revision": v.Revision, "jobId": *job})
			}
		}
		return &cliError{exitFailed, "couldn't find that project version"}
	}
	return usage("projects list [--archived] | get ID | versions ID | version ID V | seal ID | slice ID V --job SLICE")
}

func cliLibrary(args []string) error {
	flags := newFlags("library")
	pos, err := parseInterspersed(flags.FlagSet, args)
	if err != nil {
		return err
	}
	c, cancel, err := flags.client()
	if err != nil {
		return err
	}
	defer cancel()
	verb := "get"
	if len(pos) > 0 {
		verb, pos = pos[0], pos[1:]
	}
	switch {
	case verb == "get" && len(pos) == 0:
		return c.show("GET", "/api/v1/library", nil)
	case verb == "export" && len(pos) == 0:
		body, err := readData(*flags.data)
		if err != nil || body == nil {
			return cmp.Or(err, usage("library export --data '{\"kind\":\"filament\",\"ids\":[...]}' [-o FILE]"))
		}
		if *flags.output != "" {
			return c.save("/api/v1/library/export", body, *flags.output)
		}
		return c.show("POST", "/api/v1/library/export", body)
	case verb == "import" && len(pos) > 0:
		var buf bytes.Buffer
		form := multipart.NewWriter(&buf)
		for _, path := range pos {
			raw, err := os.ReadFile(path)
			if err != nil {
				return err
			}
			part, err := form.CreateFormFile("file", filepath.Base(path))
			if err != nil {
				return err
			}
			part.Write(raw)
		}
		form.Close()
		_, err := c.do("POST", "/api/v1/library/import", rawBody{form.FormDataContentType(), &buf}, nil, os.Stdout)
		return err
	}
	return usage("library get | import FILE... | export --data JSON [-o FILE]")
}

type rawBody struct {
	contentType string
	io.Reader
}

func apiCLIPath(path string) string {
	for _, prefix := range []string{"/api/", "/compat/", "/healthz", "/about", "/openapi.json", "/llms.txt", "/.well-known/"} {
		if strings.HasPrefix(path, prefix) {
			return path
		}
	}
	return "/api/v1" + path
}

func cliAPI(args []string) error {
	flags := newFlags("api")
	var rawHeaders multi
	flags.Var(&rawHeaders, "header", "extra request header \"Key: Value\", repeatable")
	pos, err := parseInterspersed(flags.FlagSet, args)
	if err != nil {
		return err
	}
	if len(pos) != 2 || !strings.HasPrefix(pos[1], "/") || strings.HasPrefix(pos[1], "//") {
		return usage("api METHOD /PATH [--data JSON|@FILE|-] [--header \"K: V\"]... [-o FILE]")
	}
	headers := map[string]string{}
	for _, h := range rawHeaders {
		key, value, ok := strings.Cut(h, ":")
		if !ok || strings.TrimSpace(key) == "" {
			return usage("--header takes \"Key: Value\"")
		}
		headers[strings.TrimSpace(key)] = strings.TrimSpace(value)
	}
	c, cancel, err := flags.client()
	if err != nil {
		return err
	}
	defer cancel()
	body, err := readData(*flags.data)
	if err != nil {
		return err
	}
	method, path := strings.ToUpper(pos[0]), apiCLIPath(pos[1])
	if *flags.output == "" {
		_, err = c.do(method, path, body, headers, os.Stdout)
		return err
	}
	f, err := os.CreateTemp(filepath.Dir(*flags.output), ".pancake-output-*")
	if err != nil {
		return err
	}
	defer os.Remove(f.Name())
	_, err = c.do(method, path, body, headers, f)
	if err = errors.Join(err, f.Close()); err != nil {
		return err
	}
	return os.Rename(f.Name(), *flags.output)
}

func cliToken(args []string) error {
	if len(args) == 0 {
		return usage("token create | list | revoke ID")
	}
	flags := flag.NewFlagSet("token", flag.ContinueOnError)
	name := flags.String("name", "", "token name")
	scopes := flags.String("scopes", "", "comma-separated scopes: read,slice,print,admin")
	asJSON := flags.Bool("json", false, "print the API JSON")
	pos, err := parseInterspersed(flags, args[1:])
	if err != nil {
		return err
	}
	c := newClient(*asJSON)
	switch args[0] {
	case "create":
		if *name == "" || *scopes == "" || len(pos) != 0 {
			return usage("token create --name NAME --scopes read,slice,print,admin")
		}
		var result createdToken
		if _, err := c.do("POST", "/api/v1/tokens", tokenRequest{*name, strings.Split(*scopes, ",")}, nil, &result); err != nil {
			return err
		}
		if *asJSON {
			return json.NewEncoder(os.Stdout).Encode(result)
		}
		fmt.Fprintln(os.Stdout, result.Secret)
	case "list":
		if len(pos) != 0 {
			return usage("token list doesn't take a token ID")
		}
		var list tokenList
		if _, err := c.do("GET", "/api/v1/tokens", nil, nil, &list); err != nil {
			return err
		}
		if *asJSON {
			return json.NewEncoder(os.Stdout).Encode(list)
		}
		for _, token := range list.Tokens {
			fmt.Printf("%s  %s  %s\n", token.ID, token.Name, strings.Join(token.Scopes, ","))
		}
	case "revoke":
		if len(pos) != 1 {
			return usage("token revoke ID")
		}
		_, err := c.do("DELETE", "/api/v1/tokens/"+url.PathEscape(pos[0]), nil, nil, nil)
		return err
	default:
		return usage("token create | list | revoke ID")
	}
	return nil
}
