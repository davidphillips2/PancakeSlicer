package main

import (
	"archive/zip"
	"encoding/json"
	"fmt"
	"net/http"
	"os"
	"path/filepath"
	"strings"
	"testing"
	"time"
)

const testGcode = "; total layer number: 2\n;LAYER_CHANGE\n;Z:0.2\n;TYPE:Outer wall\nG1 X1 Y1 E1\nM600\n;LAYER_CHANGE\n;Z:0.4\n;TYPE:Sparse infill\nG1 X2 Y2 E1\nM600 ; again\n" +
	"; printer_model = %s\n; printable_area = 0x0,250x0,250x250,0x250\n; nozzle_diameter = 0.4\n; filament_type = PLA\n; filament_colour = #FFFFFF\n; layer_height = %s\n; filament used [mm] = 100\n"

func finishedJob(t *testing.T, s *Server, model, height string) *Job {
	t.Helper()
	j, err := s.jobs.NewJob("test", false)
	if err != nil {
		t.Fatal(err)
	}
	j.Request = JobRequest{Output: "gcode", Filename: "part.gcode"}
	if err := os.WriteFile(j.OutputPath("gcode"), []byte(fmt.Sprintf(testGcode, model, height)), 0600); err != nil {
		t.Fatal(err)
	}
	s.jobs.addFinished(j)
	return j
}

func checksOf(out map[string]any) map[string]string {
	list := map[string]string{}
	for _, raw := range out["checks"].([]any) {
		check := raw.(map[string]any)
		list[check["id"].(string)] = check["status"].(string)
	}
	return list
}

func TestPreflightNeverTouchesThePrinter(t *testing.T) {
	s, handler, fake := printerTestServer(t)
	j := finishedJob(t, s, "Voron 2.4", "0.2")
	tokens := mintTokens(t, s)
	send, check := "/api/v1/slices/"+j.ID+"/send", "/api/v1/slices/"+j.ID+"/preflight"
	out := answer(t, ask(t, handler, "GET", check+"?printer=voron", "", tokens["read"]), 200)
	if out["ready"] != true || out["verdict"] != "review" || out["dry_run"] != true || out["filename"] != "part.gcode" {
		t.Errorf("preflight: %v", out)
	}
	if list := checksOf(out); list["printer"] != "pass" || list["idle"] != "pass" || list["file"] != "pass" || list["filament"] != "unknown" {
		t.Errorf("checks: %v", list)
	}
	answer(t, ask(t, handler, "POST", send, `{"printer":"voron","dry_run":true}`, tokens["read"]), 403)
	dry := answer(t, ask(t, handler, "POST", send, `{"printer":"voron","dry_run":true}`, tokens["print"]), 200)
	if dry["verdict"] != out["verdict"] || len(fake.uploads) != 0 || j.transferView() != nil || len(s.sends.history.list) != 0 {
		t.Fatalf("a dry run did something: %v, uploads %v", dry, fake.uploads)
	}
	answer(t, ask(t, handler, "GET", check, "", tokens["read"]), 400)
	answer(t, ask(t, handler, "GET", check+"?printer=nobody", "", tokens["read"]), 404)

	fake.state("printing")
	s.sends.hub.poke("voron")
	waitFor(t, func() bool { st, _ := s.sends.hub.current("voron"); return st.State == "printing" })
	out = answer(t, ask(t, handler, "GET", check+"?printer=voron", "", tokens["read"]), 200)
	if out["ready"] != false || out["verdict"] != "blocked" || checksOf(out)["idle"] != "fail" {
		t.Errorf("while printing: %v", out)
	}
	if out = answer(t, ask(t, handler, "GET", check+"?printer=voron&start=false", "", tokens["read"]), 200); out["ready"] != true {
		t.Errorf("upload only while printing: %v", out)
	}
	fake.state("standby")
	s.sends.hub.poke("voron")
	waitFor(t, func() bool { st, _ := s.sends.hub.current("voron"); return st.State == "idle" })

	body, _ := json.Marshal(dry["send"])
	sent := answer(t, ask(t, handler, "POST", send+"?wait=10", string(body), tokens["print"]), 200)
	if sent["state"] != "done" || fmt.Sprint(fake.uploads) != "[part.gcode]" {
		t.Errorf("send: %v, uploads %v", sent, fake.uploads)
	}
	waited := answer(t, ask(t, handler, "POST", "/api/v1/slices/"+j.ID+"/wait", `{"for":"send","timeout_s":5}`, tokens["read"]), 200)
	if waited["done"] != true || waited["timed_out"] != false || waited["transfer"].(map[string]any)["id"] != sent["id"] {
		t.Errorf("wait for send: %v", waited)
	}
	if waited = answer(t, ask(t, handler, "GET", "/api/v1/slices/"+j.ID+"/wait?for=print&timeout=1", "", tokens["read"]), 200); waited["done"] != false || waited["timed_out"] != true {
		t.Errorf("wait for print: %v", waited)
	}
	go func() {
		s.sends.hub.set(s.sends.hub.monitors["voron"], PrinterStatus{Online: true, State: "printing", File: "part.gcode"})
		time.Sleep(50 * time.Millisecond)
		s.sends.hub.set(s.sends.hub.monitors["voron"], PrinterStatus{Online: true, State: "finished", File: "part.gcode"})
	}()
	waited = answer(t, ask(t, handler, "GET", "/api/v1/slices/"+j.ID+"/wait?for=print&timeout=5", "", tokens["read"]), 200)
	if waited["done"] != true || waited["transfer"].(map[string]any)["job_end"] != "finished" {
		t.Errorf("wait for the end: %v", waited)
	}

	prints := answer(t, ask(t, handler, "GET", "/api/v1/prints?printer=voron", "", tokens["read"]), 200)
	if prints["total"] != 1.0 {
		t.Fatalf("archive: %v", prints)
	}
	one := "/api/v1/prints/" + j.ID
	if out := answer(t, ask(t, handler, "GET", one, "", tokens["read"]), 200); out["reprintable"] != true || len(out["sends"].([]any)) != 1 {
		t.Errorf("print: %v", out)
	}
	if w := ask(t, handler, "GET", one+"/gcode", "", tokens["read"]); w.Body.String() != fmt.Sprintf(testGcode, "Voron 2.4", "0.2") {
		t.Errorf("download: %d %q", w.Code, w.Body)
	}
	item := answer(t, ask(t, handler, "POST", "/api/v1/print-queue", `{"print":"`+j.ID+`","printer":"voron","options":{"printer":"voron","dry_run":true}}`, tokens["print"]), 201)
	answer(t, ask(t, handler, "DELETE", one, "", tokens["print"]), 409)
	queued := "/api/v1/print-queue/" + item["id"].(string)
	if out := answer(t, ask(t, handler, "GET", queued, "", tokens["read"]), 200); out["print"] != j.ID || strings.Contains(fmt.Sprint(out["options"]), "dry_run") {
		t.Errorf("queued: %v", out)
	}
	fleet := answer(t, ask(t, handler, "GET", "/api/v1/fleet/summary", "", tokens["read"]), 200)
	printer := fleet["printers"].([]any)[0].(map[string]any)
	if printer["queued"] != 1.0 || printer["next_queued"] != item["id"] || fleet["queue"].(map[string]any)["total"] != 1.0 {
		t.Errorf("fleet queue: %v", fleet)
	}
	answer(t, ask(t, handler, "DELETE", queued, "", tokens["print"]), 204)
	answer(t, ask(t, handler, "DELETE", one, "", tokens["read"]), 403)
	answer(t, ask(t, handler, "DELETE", one, "", tokens["print"]), 204)
	if out := answer(t, ask(t, handler, "GET", one, "", tokens["read"]), 200); out["reprintable"] != false {
		t.Errorf("after deleting: %v", out)
	}
	answer(t, ask(t, handler, "GET", one+"/gcode", "", tokens["read"]), 410)
}

func bambuJob(t *testing.T, s *Server, material, color string) *Job {
	t.Helper()
	j, err := s.jobs.NewJob("test", false)
	if err != nil {
		t.Fatal(err)
	}
	j.Request = JobRequest{Output: "gcode.3mf", Filename: "part.gcode.3mf"}
	f, err := os.Create(j.OutputPath("gcode.3mf"))
	if err != nil {
		t.Fatal(err)
	}
	z := zip.NewWriter(f)
	for name, text := range map[string]string{
		"Metadata/plate_1.gcode":         "G28\n",
		"Metadata/model_settings.config": `<config><plate><metadata key="filament_maps" value="1"/></plate></config>`,
		"Metadata/slice_info.config":     `<config><plate><filament id="1" type="` + material + `" color="` + color + `" used_for_object="true"/></plate></config>`,
	} {
		w, _ := z.Create(name)
		w.Write([]byte(text))
	}
	if z.Close() != nil || f.Close() != nil {
		t.Fatal("couldn't write the package")
	}
	s.jobs.addFinished(j)
	return j
}

func TestBambuPreflightAgreesWithTheRealSend(t *testing.T) {
	startFakeBambu(t, fmt.Sprintf(classicReport, 0), nil)
	s, handler, _ := printerTestServer(t)
	host, policy := lanAddress(t)
	credential := filepath.Join(t.TempDir(), "code")
	os.WriteFile(credential, []byte("12345678"), 0600)
	s.sends.mu.Lock()
	s.sends.conns = append(s.sends.conns, &PrinterConfig{Printer: "p1s", Name: "P1S", Kind: "bambu-lan", Host: host, hosts: policy, Serial: "TEST", TLS: "tofu", CredentialFile: credential})
	s.sends.mu.Unlock()
	s.sends.hub.changed()
	for _, row := range []struct {
		material, color, trays string
		ready                  bool
		tray, code             string
	}{
		{"PETG", "#FF0000", "", true, "ams0.1", ""},
		{"PLA", "#FFFFFF", "", true, "ams0.0", ""},
		{"PLA", "#FFFFFF", `{"1":"ams0.1"}`, false, "ams0.1", "slot_mismatch"},
		{"PLA", "#FFFFFF", `{"1":"ams0.3"}`, false, "ams0.3", "slot_tray_empty"},
		{"TPU", "#00FF00", "", false, "", "slot_mismatch"},
	} {
		j := bambuJob(t, s, row.material, row.color)
		body := `{"printer":"p1s"`
		if row.trays != "" {
			body += `,"trays":` + row.trays
		}
		path := "/api/v1/slices/" + j.ID + "/send"
		dry := answer(t, ask(t, handler, "POST", path, body+`,"dry_run":true}`, ""), 200)
		plan := dry["plan"].(map[string]any)["slots"].([]any)[0].(map[string]any)
		code := ""
		for _, raw := range dry["checks"].([]any) {
			if check := raw.(map[string]any); check["id"] == "file" && check["status"] == "fail" {
				code, _ = check["code"].(string)
			}
		}
		if dry["ready"] != row.ready || code != row.code || row.tray != "" && plan["tray"] != row.tray {
			t.Errorf("%s %s: ready %v, code %q, plan %v, checks %v", row.material, row.trays, dry["ready"], code, plan, dry["checks"])
		}
		s.sends.mu.Lock()
		clear(s.sends.buckets)
		s.sends.mu.Unlock()
		w := ask(t, handler, "POST", path+"?wait=10", body+"}", "")
		if accepted := w.Code < 300; accepted != row.ready || !row.ready && !strings.Contains(w.Body.String(), row.code) {
			t.Errorf("%s %s: the real send said %d %s", row.material, row.trays, w.Code, w.Body)
		}
	}
}

func TestFleetSummary(t *testing.T) {
	s, handler, fake := printerTestServer(t, storedPrinter{ID: "00000000000000a3", Printer: "gone", Name: "Gone", Kind: "octoprint", URL: "http://192.0.2.9"})
	fake.mu.Lock()
	fake.status["print_stats"] = map[string]any{"state": "printing", "filename": "part.gcode", "print_duration": 60.0}
	fake.status["virtual_sdcard"] = map[string]any{"progress": 0.25}
	fake.mu.Unlock()
	s.sends.hub.poke("voron")
	waitFor(t, func() bool { st, _ := s.sends.hub.current("voron"); return st.State == "printing" })
	out := answer(t, ask(t, handler, "GET", "/api/v1/fleet/summary?wait=8", "", ""), 200)
	counts := out["counts"].(map[string]any)
	if out["settled"] != true || counts["printers"] != 2.0 || counts["printing"] != 1.0 || counts["offline"] != 1.0 || counts["ready"] != 0.0 {
		t.Errorf("counts %v, settled %v", counts, out["settled"])
	}
	rows := map[string]map[string]any{}
	for _, raw := range out["printers"].([]any) {
		row := raw.(map[string]any)
		rows[row["printer"].(string)] = row
	}
	voron, gone := rows["voron"], rows["gone"]
	if voron["not_ready_because"] != "printing" || voron["progress_pct"] != 25.0 || voron["file"] != "part.gcode" || voron["bed"].(map[string]any)["actual"] != 24.0 || voron["raw_gcode"] != true {
		t.Errorf("voron: %v", voron)
	}
	if gone["online"] != false || gone["ready"] != false || gone["not_ready_because"] != "offline" {
		t.Errorf("gone: %v", gone)
	}
	detail := answer(t, ask(t, handler, "GET", "/api/v1/printer-connections/voron", "", ""), 200)
	if detail["status"].(map[string]any)["state"] != "printing" || detail["has_secret"] != true || detail["credentials_endpoint"] != credentialsPath {
		t.Errorf("detail: %v", detail)
	}
	diagnostics := answer(t, ask(t, handler, "GET", "/api/v1/diagnostics", "", ""), 200)
	if diagnostics["status"] != "degraded" || !strings.Contains(fmt.Sprint(diagnostics["problems"]), "Gone is offline") {
		t.Errorf("diagnostics: %v", diagnostics)
	}
}

func TestStatusIsFreshWhenNobodyWasWatching(t *testing.T) {
	s, handler, fake := printerTestServer(t)
	hub := s.sends.hub
	online := func() bool { st, _ := hub.current("voron"); return st.Online }
	waitFor(t, online)
	age := func() {
		hub.mu.Lock()
		hub.monitors["voron"].pollAt = time.Now().Add(-10 * time.Second)
		hub.mu.Unlock()
	}
	for _, row := range []struct {
		name, state string
		read        func() string
	}{
		{"fleet summary", "printing", func() string {
			out := answer(t, ask(t, handler, "GET", "/api/v1/fleet/summary", "", ""), 200)
			return out["printers"].([]any)[0].(map[string]any)["state"].(string)
		}},
		{"printer status", "paused", func() string {
			return answer(t, ask(t, handler, "GET", "/api/v1/printers/voron/status", "", ""), 200)["state"].(string)
		}},
		{"connection", "printing", func() string {
			return answer(t, ask(t, handler, "GET", "/api/v1/printer-connections/voron", "", ""), 200)["status"].(map[string]any)["state"].(string)
		}},
		{"raw G-code guard", "paused", func() string {
			out := answer(t, ask(t, handler, "POST", "/api/v1/printer-connections/voron/gcode", `{"gcode":"G28"}`, ""), 409)
			return strings.Fields(strings.SplitN(out["detail"].(string), " is ", 2)[1])[0][:6]
		}},
	} {
		fake.state(row.state)
		time.Sleep(200 * time.Millisecond)
		age()
		began := time.Now()
		if got := row.read(); got != row.state {
			t.Errorf("%s said %q, the printer is %s", row.name, got, row.state)
		}
		if took := time.Since(began); took > 2*time.Second {
			t.Errorf("%s took %s", row.name, took)
		}
	}
	if len(fake.sent()) != 0 {
		t.Errorf("G-code reached a paused printer: %q", fake.sent())
	}
}

func TestFleetSummaryWithoutPrinters(t *testing.T) {
	_, handler := apiTestServer(t, nil)
	out := answer(t, ask(t, handler, "GET", "/api/fleet/summary", "", ""), 200)
	if out["enabled"] != false || len(out["printers"].([]any)) != 0 || out["settled"] != true {
		t.Errorf("%v", out)
	}
}

func TestWaitOnAJob(t *testing.T) {
	s, handler := apiTestServer(t, nil)
	j, err := s.jobs.NewJob("test", false)
	if err != nil {
		t.Fatal(err)
	}
	j.Request = JobRequest{Output: "gcode"}
	j.setState(StateQueued, "")
	s.jobs.mu.Lock()
	s.jobs.jobs[j.ID] = j
	s.jobs.mu.Unlock()
	if out := answer(t, ask(t, handler, "GET", "/api/jobs/"+j.ID+"/wait?timeout=1", "", ""), 200); out["timed_out"] != true || out["slice"].(map[string]any)["state"] != "queued" {
		t.Errorf("unfinished: %v", out)
	}
	time.AfterFunc(100*time.Millisecond, func() { j.setState(StatePreparing, ""); j.setState(StateDone, "") })
	began := time.Now()
	if out := answer(t, ask(t, handler, "GET", "/api/jobs/"+j.ID+"?wait=10", "", ""), 200); out["state"] != "done" || time.Since(began) > 5*time.Second {
		t.Errorf("wait: %v after %s", out["state"], time.Since(began))
	}
	answer(t, ask(t, handler, "GET", "/api/jobs/"+j.ID+"/wait?for=lunch", "", ""), 400)
	answer(t, ask(t, handler, "GET", "/api/jobs/"+j.ID+"/wait?for=send", "", ""), 404)
}

func TestSlicesStayPrivateToTheirToken(t *testing.T) {
	s, handler := apiTestServer(t, nil)
	tokens := mintTokens(t, s)
	mine, theirs := finishedJob(t, s, "A", "0.2"), finishedJob(t, s, "A", "0.3")
	for _, token := range s.tokens.doc.Tokens {
		if token.Name == "slice" {
			mine.Owner = token.ID
		}
		if token.Name == "print" {
			theirs.Owner = token.ID
		}
	}
	for _, path := range []string{"", "/wait", "/inspect?fields=gcode&layer=1", "/preflight?printer=x"} {
		if w := ask(t, handler, "GET", "/api/v1/slices/"+theirs.ID+path, "", tokens["slice"]); w.Code != 404 {
			t.Errorf("%s of someone else's slice: %d", path, w.Code)
		}
	}
	answer(t, ask(t, handler, "GET", "/api/v1/slices/"+mine.ID+"/compare?other="+theirs.ID, "", tokens["slice"]), 404)
}

func TestGcodeExcerpts(t *testing.T) {
	s, handler := apiTestServer(t, nil)
	j := finishedJob(t, s, "A", "0.2")
	read := func(query string) map[string]any {
		t.Helper()
		return answer(t, ask(t, handler, "GET", "/api/v1/slices/"+j.ID+"/inspect?fields=gcode&"+query, "", ""), 200)["gcode"].(map[string]any)
	}
	out := read("search=m600&context=1")
	first, second := out["matches"].([]any)[0].(map[string]any), out["matches"].([]any)[1].(map[string]any)
	if out["total_matches"] != 2.0 || first["line"] != 6.0 || first["layer"] != 1.0 || first["z_mm"] != 0.2 || first["feature"] != "Outer wall" || second["layer"] != 2.0 {
		t.Errorf("search: %v", out)
	}
	if fmt.Sprint(first["before"], first["after"]) != "[G1 X1 Y1 E1] [;LAYER_CHANGE]" {
		t.Errorf("context: %v %v", first["before"], first["after"])
	}
	if out = read("search=^m600$&regex=1"); out["total_matches"] != 1.0 {
		t.Errorf("regex: %v", out)
	}
	if out = read("search=M600&layer=2"); out["total_matches"] != 1.0 {
		t.Errorf("search in a layer: %v", out)
	}
	if out = read("search=M600&limit=1"); out["next_offset"] != 1.0 {
		t.Errorf("paging: %v", out)
	}
	out = read("layer=1&limit=3")
	if fmt.Sprint(out["lines"]) != "[;LAYER_CHANGE ;Z:0.2 ;TYPE:Outer wall]" || out["next_offset"] != 3.0 || out["z_mm"] != 0.2 {
		t.Errorf("layer: %v", out)
	}
	if out = read("layer=1&offset=3"); fmt.Sprint(out["lines"]) != "[G1 X1 Y1 E1 M600]" || out["next_offset"] != nil {
		t.Errorf("rest of the layer: %v", out)
	}
	if out = read("line=5&limit=1"); fmt.Sprint(out["lines"]) != "[G1 X1 Y1 E1]" {
		t.Errorf("line: %v", out)
	}
	for _, query := range []string{"layer=3", "search=(&regex=1", "search=;TYPE", ""} {
		answer(t, ask(t, handler, "GET", "/api/v1/slices/"+j.ID+"/inspect?fields=gcode&"+query, "", ""), 400)
	}
}

func TestSettingDiffs(t *testing.T) {
	s, _ := apiTestServer(t, nil)
	diffs := s.settingDiffs(map[string]string{"layer_height": "0.2", "wall_loops": "2", "filament used [mm]": "100"}, map[string]string{"layer_height": "0.3", "wall_loops": "2", "filament used [mm]": "90"})
	if len(diffs) != 1 || diffs[0] != (settingDiff{"layer_height", "Layer height", "0.2", "0.3"}) {
		t.Errorf("%+v", diffs)
	}
}

func slab(st *moveStream, role uint8, z, x float32) {
	first := len(st.moves)
	for y := float32(0); y < 20; y += 0.4 {
		st.moves = append(st.moves, move{x: x, y: y, z: z, typ: mvTravel}, move{x: x + 20, y: y, z: z, typ: mvExtrude, role: role, width: 0.4, mm3: 0.08, feed: 50, time: 0.4})
	}
	st.layers = append(st.layers, printLayer{first, len(st.moves), z})
}

func islandLayers(a *analysis) []int {
	out := []int{}
	for _, h := range a.hotspots {
		if h.Kind == "floating_island" {
			out = append(out, h.Layer)
		}
	}
	return out
}

func TestIslandsKnowAboutSeparateSupportLayers(t *testing.T) {
	const wall, support = 4, 14
	held := &moveStream{moves: []move{{}}}
	slab(held, wall, 0.2, 0)
	for z := float32(0.4); z < 3; z += 0.2 {
		slab(held, support, z-0.05, 40)
		slab(held, wall, z, 0)
	}
	a := analyze(held)
	if got := islandLayers(a); len(got) != 0 {
		t.Errorf("a solid block next to supports floats at layers %v", got)
	}
	if a.layerHeight < 0.19 || a.layerHeight > 0.21 {
		t.Errorf("layer height %g", a.layerHeight)
	}
	loose := &moveStream{moves: []move{{}}}
	for z := float32(0.2); z < 2; z += 0.2 {
		slab(loose, wall, z, 0)
	}
	slab(loose, wall, 2, 60)
	if got := islandLayers(analyze(loose)); fmt.Sprint(got) != fmt.Sprint([]int{len(loose.layers)}) {
		t.Errorf("a slab in mid-air was found at layers %v", got)
	}
}

func TestInspectChecks(t *testing.T) {
	st := &moveStream{moves: []move{{}}}
	slab(st, 2, 0.2, 240)
	a := analyze(st)
	report := &SliceInspect{}
	report.Summary.BBoxBrim, report.Summary.TimeS = a.withBrim.bounds(), 100
	j := &Job{Dir: t.TempDir()}
	report.deepen(j, a, map[string]string{"printable_area": "0x0,250x0,250x250,0x250", "nozzle_diameter": "0.6", "printable_height": "200"})
	status := map[string]string{}
	for _, check := range report.Checks {
		status[check.ID] = check.Status
	}
	if status["bed_fit"] != "warn" || status["thin_walls"] != "warn" || status["islands"] != "pass" || report.Bed.Fits || report.Bed.Margin != -10.2 {
		t.Errorf("%v %+v", status, report.Bed)
	}
	if f := report.Features[0]; f.Feature != "outer_wall" || f.LengthMM != 1020 || f.Volume != 81.6 || f.TimePct != 20.4 || f.AvgSpeed != 50 {
		t.Errorf("%+v", f)
	}
}

func TestMergePatch(t *testing.T) {
	got := string(mergePatch(json.RawMessage(`{"a":1,"b":{"c":1,"d":2},"e":[1]}`), json.RawMessage(`{"a":null,"b":{"c":3},"e":[2],"f":"x"}`)))
	if got != `{"b":{"c":3,"d":2},"e":[2],"f":"x"}` {
		t.Error(got)
	}
}

func TestLibraryItems(t *testing.T) {
	s, handler := apiTestServer(t, nil)
	tokens := mintTokens(t, s)
	answer(t, ask(t, handler, "GET", "/api/v1/library/nonsense", "", tokens["read"]), 404)
	answer(t, ask(t, handler, "POST", "/api/v1/library/processes", `{"name":"Mine"}`, tokens["print"]), 403)
	added := answer(t, ask(t, handler, "POST", "/api/v1/library/processes", `{"id":"profile:p1","name":"Mine","preferredHeight":0.2}`, tokens["admin"]), 201)
	if added["item"].(map[string]any)["id"] != "profile:p1" {
		t.Fatalf("%v", added)
	}
	answer(t, ask(t, handler, "POST", "/api/v1/library/processes", `{"id":"p2","name":"Other"}`, tokens["admin"]), 400)
	answer(t, ask(t, handler, "POST", "/api/v1/library/processes", `{"id":"profile:p1","name":"Again"}`, tokens["admin"]), 409)
	if out := answer(t, ask(t, handler, "POST", "/api/v1/library/processes", `{"name":"Unnumbered"}`, tokens["admin"]), 201); !strings.HasPrefix(out["item"].(map[string]any)["id"].(string), "profile:") {
		t.Errorf("%v", out)
	}
	changed := answer(t, ask(t, handler, "PATCH", "/api/v1/library/processes/Mine", `{"preferredHeight":0.16}`, tokens["admin"]), 200)
	if changed["item"].(map[string]any)["preferredHeight"] != 0.16 || changed["item"].(map[string]any)["name"] != "Mine" || changed["item"].(map[string]any)["revision"] != 1.0 || changed["revision"].(float64) <= added["revision"].(float64) {
		t.Errorf("%v", changed)
	}
	answer(t, ask(t, handler, "PATCH", "/api/v1/library/processes/profile:p1", `{"id":"p2"}`, tokens["admin"]), 400)
	answer(t, ask(t, handler, "PATCH", "/api/v1/library/processes/p9", `{}`, tokens["admin"]), 404)
	answer(t, ask(t, handler, "DELETE", "/api/v1/library/processes/profile:p1", "", tokens["admin"]), 204)
	answer(t, ask(t, handler, "GET", "/api/v1/library/processes/profile:p1", "", tokens["read"]), 404)
}

func TestWhoAmIAndLogs(t *testing.T) {
	s, handler := apiTestServer(t, nil)
	if out := answer(t, ask(t, handler, "GET", "/api/v1/sessions", "", ""), 200); out["required"] != false || len(out["scopes"].([]any)) != 4 {
		t.Errorf("%v", out)
	}
	tokens := mintTokens(t, s)
	if out := answer(t, ask(t, handler, "GET", "/api/v1/sessions", "", tokens["print"]), 200); fmt.Sprint(out["scopes"], out["token_name"]) != "[read print]print" {
		t.Errorf("%v", out)
	}
	if out := answer(t, ask(t, handler, "GET", "/api/v1/sessions", "", ""), 200); out["signed_in"] != false || len(out["scopes"].([]any)) != 0 {
		t.Errorf("%v", out)
	}
	fmt.Fprintln(serverLog, "needle one")
	fmt.Fprintln(serverLog, "needle two")
	if out := answer(t, ask(t, handler, "GET", "/api/v1/logs?search=NEEDLE&lines=1&format=json", "", tokens["admin"]), 200); out["total"] != 2.0 || fmt.Sprint(out["lines"]) != "[needle two]" {
		t.Errorf("%v", out)
	}
	answer(t, ask(t, handler, "GET", "/api/v1/logs", "", tokens["print"]), 403)
	if w := ask(t, handler, "GET", "/api/v1/diagnostics", "", tokens["read"]); w.Code != http.StatusOK || strings.Contains(w.Body.String(), "needle") {
		t.Errorf("diagnostics: %d", w.Code)
	}
}

func TestDeletingAPrintKeepsOtherFiles(t *testing.T) {
	a := newPrintArchive(t.TempDir(), 0)
	id := strings.Repeat("a", 32)
	os.MkdirAll(filepath.Join(a.dir, id), 0700)
	for _, name := range []string{"print.gcode", "print.json", printThumbnail} {
		os.WriteFile(a.path(id, name), []byte("x"), 0600)
	}
	if err := a.forget(&printRecord{ID: id, Output: "gcode"}); err != nil {
		t.Fatal(err)
	}
	left, _ := os.ReadDir(filepath.Join(a.dir, id))
	if len(left) != 2 {
		t.Errorf("%v", left)
	}
}
