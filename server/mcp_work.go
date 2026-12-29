package main

import (
	"bytes"
	"cmp"
	"encoding/base64"
	"encoding/json"
	"fmt"
	"io"
	"mime/multipart"
	"net/http"
	"net/url"
	"os"
	"path/filepath"
	"regexp"
	"slices"
	"strconv"
	"strings"
	"time"

	"github.com/OrcaSlicer/OrcaSlicer/server/cli"
	"github.com/OrcaSlicer/OrcaSlicer/server/resolve"
)

func mcpQueue(a *mcpAPI, in mcpArgs) (any, error) {
	const base = "/api/v1/print-queue"
	action := in.or("action", "list")
	item := base + "/" + url.PathEscape(in.text("id"))
	printer := ""
	if in.text("printer") != "" {
		id, err := a.printer(in.text("printer"))
		if err != nil {
			return nil, err
		}
		printer = id
	}
	switch action {
	case "list":
		var view printQueueView
		if err := a.get(base, &view); err != nil {
			return nil, err
		}
		if in.on("verbose") {
			return view, nil
		}
		rows := []map[string]any{}
		for i, q := range view.Items {
			row := map[string]any{"id": q.ID, "position": i + 1, "file": q.Filename, "print_id": q.Print}
			if q.Printer != "" {
				row["printer"] = q.Printer
			}
			if q.Error != "" {
				row["error"] = q.Error
			}
			if q.Transfer != "" {
				row["sending"] = true
			}
			if q.Summary != nil {
				row["time_s"], row["filament_g"], row["model"] = q.Summary.TimeS, r2(q.Summary.Grams), q.Summary.Model
			}
			row["printers"] = mcpMatches(q.Matches)
			rows = append(rows, row)
		}
		return map[string]any{"items": rows, "next_by_printer": view.Next}, nil
	case "add":
		body := in.pick("options")
		if in.has("job_id") == in.has("print_id") {
			return nil, mcpBad("argument_missing", "slice_model gives a job_id, reprints lists print ids", "add needs job_id or print_id")
		}
		if in.has("job_id") {
			body["job"] = in.text("job_id")
		} else {
			body["print"] = in.text("print_id")
		}
		if printer != "" {
			body["printer"] = printer
		}
		return a.pass("POST", base, body)
	}
	if err := in.need("id"); err != nil {
		return nil, err
	}
	switch action {
	case "move":
		body := map[string]any{}
		if in.has("before") {
			body["before"] = in.text("before")
		}
		if in.has("printer") {
			body["printer"] = printer
		}
		if len(body) == 0 {
			body["before"] = ""
		}
		return a.pass("PATCH", item, body)
	case "remove":
		return a.pass("DELETE", item, nil)
	}
	return a.start(in, item+"/start", printer)
}

func (a *mcpAPI) start(in mcpArgs, path, printer string) (any, error) {
	if err := in.need("printer"); err != nil {
		return nil, err
	}
	if err := in.confirmed("starting a print"); err != nil {
		return nil, err
	}
	body := in.pick("accept", "trays")
	body["printer"], body["bed_cleared"] = printer, in.on("bed_cleared")
	var transfer Transfer
	if err := a.do("POST", path, body, nil, &transfer); err != nil {
		return nil, err
	}
	return a.follow(transfer, in.whole("wait_seconds", 20))
}

func mcpMatches(list []printMatch) []string {
	out := []string{}
	for _, m := range list {
		problems := []string{}
		for _, p := range m.Problems {
			problems = append(problems, p.Text)
		}
		text := m.Name + ": " + m.State
		if len(problems) > 0 {
			text += "; " + strings.Join(problems, "; ")
		} else if m.Idle {
			text += ", ready"
		}
		out = append(out, text)
	}
	return out
}

func mcpReprints(a *mcpAPI, in mcpArgs) (any, error) {
	action, printer := in.or("action", "list"), ""
	if in.text("printer") != "" {
		id, err := a.printer(in.text("printer"))
		if err != nil {
			return nil, err
		}
		printer = id
	}
	if action == "list" {
		var view struct {
			Sends []sendView `json:"sends"`
			Total int        `json:"total"`
		}
		if _, err := a.connections(); err != nil {
			return nil, err
		}
		if err := a.get("/api/v1/printer-sends"+mcpQuery("printer", printer, "limit", strconv.Itoa(max(1, in.whole("limit", 10))), "offset", strconv.Itoa(in.whole("offset", 0))), &view); err != nil {
			return nil, err
		}
		if in.on("verbose") {
			return view, nil
		}
		rows := []map[string]any{}
		for _, t := range view.Sends {
			row := map[string]any{"file": t.Filename, "printer": a.label(t.Printer, t.Name), "state": t.State, "started": t.Started.UTC().Format(time.RFC3339)}
			for key, text := range map[string]string{"print_id": t.Print, "error": t.Error, "ended": t.JobEnd, "project": t.Project} {
				if text != "" {
					row[key] = text
				}
			}
			if t.Summary != nil {
				row["reprintable"], row["time_s"], row["filament_g"] = t.Summary.Reprintable, t.Summary.TimeS, r2(t.Summary.Grams)
			}
			rows = append(rows, row)
		}
		return map[string]any{"prints": rows, "total": view.Total}, nil
	}
	if err := in.need("print_id"); err != nil {
		return nil, err
	}
	base := "/api/v1/prints/" + url.PathEscape(in.text("print_id"))
	switch action {
	case "check":
		var matches printMatches
		if err := a.get(base+"/printers"+mcpQuery("printer", printer), &matches); err != nil {
			return nil, err
		}
		return map[string]any{"printers": mcpMatches(matches.Printers)}, nil
	case "thumbnail":
		var raw bytes.Buffer
		if err := a.get(base+"/thumbnail", &raw); err != nil {
			return nil, err
		}
		return mcpCallResult{Content: []mcpContent{mcpImage(raw.Bytes(), "image/png")}}, nil
	}
	return a.start(in, base+"/start", printer)
}

const mcpSession = "mcp-agent"

func (a *mcpAPI) operation(fields map[string]any) map[string]any {
	fields["operationId"] = "mcp-" + randomText(12)
	return fields
}

type mcpProjectMeta struct {
	ID       string `json:"id"`
	Name     string `json:"name"`
	Objects  int    `json:"objects"`
	Revision uint64 `json:"revision"`
	SavedAt  int64  `json:"savedAt"`
	Folder   string `json:"folderId"`
}

func (a *mcpAPI) project(name string, archived bool) (*mcpProjectMeta, error) {
	var list []mcpProjectMeta
	if err := a.get("/api/v1/projects"+mcpQuery("archived", map[bool]string{true: "1"}[archived]), &list); err != nil {
		return nil, err
	}
	ids, names := []string{}, map[string]string{}
	for _, p := range list {
		ids = append(ids, p.ID)
		names[p.ID] = p.Name
	}
	id, err := matchName("project", name, ids, names, true)
	if err != nil {
		return nil, mcpNear(err, "name_ambiguous", "use the project id from projects action=list")
	}
	at := slices.IndexFunc(list, func(p mcpProjectMeta) bool { return p.ID == id })
	if id == "" || at < 0 {
		known := []string{}
		for _, p := range list {
			known = append(known, p.Name)
		}
		return nil, mcpMissing("project_unknown", "projects action=list", name, fmt.Sprintf("no project matches %q", name), known)
	}
	return &list[at], nil
}

func mcpProjects(a *mcpAPI, in mcpArgs) (any, error) {
	action := in.or("action", "list")
	if action == "list" {
		var list []mcpProjectMeta
		if err := a.get("/api/v1/projects"+mcpQuery("archived", map[bool]string{true: "1"}[in.on("archived")]), &list); err != nil {
			return nil, err
		}
		rows, query := []map[string]any{}, strings.ToLower(in.text("query"))
		total, limit := 0, max(1, in.whole("limit", 20))
		for _, p := range list {
			if !strings.Contains(strings.ToLower(p.Name), query) {
				continue
			}
			if total++; len(rows) < limit {
				row := map[string]any{"id": p.ID, "name": p.Name, "objects": p.Objects, "saved": time.UnixMilli(p.SavedAt).UTC().Format(time.RFC3339)}
				if p.Folder != "" {
					row["folder"] = p.Folder
				}
				rows = append(rows, row)
			}
		}
		return map[string]any{"projects": rows, "total": total}, nil
	}
	if err := in.need("project"); err != nil {
		return nil, err
	}
	p, err := a.project(in.text("project"), action == "restore")
	if err != nil {
		return nil, err
	}
	id := url.PathEscape(p.ID)
	session := map[string]string{sessionHeader: mcpSession}
	change := func(verb string, body map[string]any) (any, error) {
		body["expectedRevision"] = p.Revision
		return a.changed("POST", "/api/v1/projects/"+id+"/"+verb, a.operation(body), session)
	}
	switch action {
	case "get":
		raw, err := a.pass("GET", "/api/v1/projects/"+id, nil)
		if err != nil || in.on("verbose") {
			return raw, err
		}
		doc, err := mcpReadPlate(raw.(json.RawMessage))
		if err != nil {
			return nil, err
		}
		return doc.summary(), nil
	case "versions":
		var view struct {
			Versions []struct {
				projectVersion
				Sends []versionSend `json:"sends"`
			} `json:"versions"`
		}
		if err := a.get("/api/v1/versions/"+id, &view); err != nil {
			return nil, err
		}
		if in.on("verbose") {
			return view, nil
		}
		rows := []map[string]any{}
		for i, v := range view.Versions {
			if i >= max(1, in.whole("limit", 20)) {
				break
			}
			changes := []string{}
			for _, c := range v.Change {
				changes = append(changes, c.Label)
			}
			row := map[string]any{"version": v.ID, "revision": v.Revision, "at": time.UnixMilli(v.At).UTC().Format(time.RFC3339), "changes": changes, "sealed": v.Sealed, "sends": len(v.Sends)}
			if v.Slice != nil {
				row["job_id"] = v.Slice.Job
			}
			rows = append(rows, row)
		}
		return map[string]any{"project": p.ID, "versions": rows, "total": len(view.Versions)}, nil
	case "rename":
		if err := in.need("name"); err != nil {
			return nil, err
		}
		return change("rename", map[string]any{"name": in.text("name")})
	case "duplicate":
		return change("duplicate", map[string]any{"name": in.or("name", p.Name+" copy"), "newId": "mcp-" + randomText(12)})
	case "archive":
		if err := in.confirmed("moving a project to the trash"); err != nil {
			return nil, err
		}
		return change("archive", map[string]any{})
	case "restore":
		return change("restore", map[string]any{})
	case "seal":
		var version projectVersion
		if err := a.do("POST", "/api/v1/versions/"+id+"/seal", map[string]any{"revision": p.Revision}, nil, &version); err != nil {
			return nil, err
		}
		return map[string]any{"project": p.ID, "version": version.ID, "sealed": version.Sealed}, nil
	case "move":
		return a.folders(func(revision uint64) (string, string, map[string]any) {
			return "POST", "/move", map[string]any{"projectIds": []string{p.ID}, "folderId": in.text("folder")}
		})
	case "slice":
		return a.slicePlate(in, p.ID)
	}
	if err := in.need("version"); err != nil {
		return nil, err
	}
	path := "/api/v1/versions/" + id + "/" + strconv.Itoa(in.whole("version", 0))
	switch action {
	case "layers":
		var layers versionLayers
		if err := a.get(path+"/layers", &layers); err != nil {
			return nil, err
		}
		return map[string]any{"project": p.ID, "version": in.whole("version", 0), "layers": len(layers.Tops), "tops_mm": layers.Tops}, nil
	case "attach_slice":
		if err := in.need("job_id"); err != nil {
			return nil, err
		}
		var version projectVersion
		if err := a.do("POST", path+"/slice", map[string]any{"revision": p.Revision, "jobId": in.text("job_id")}, nil, &version); err != nil {
			return nil, err
		}
		return map[string]any{"project": p.ID, "version": version.ID, "job_id": in.text("job_id"), "sealed": version.Sealed}, nil
	}
	var view JobView
	if err := a.do("POST", path+"/open-slice", nil, nil, &view); err != nil {
		return nil, err
	}
	return map[string]any{"job_id": view.ID, "state": view.LifecycleState, "next": "slice_inspect, slice_render or send_job"}, nil
}

func (a *mcpAPI) changed(method, path string, body any, headers map[string]string) (any, error) {
	var raw json.RawMessage
	err := a.do(method, path, body, headers, &raw)
	if err != nil || len(bytes.TrimSpace(raw)) == 0 {
		return nil, err
	}
	var brief struct {
		Revision uint64 `json:"revision"`
		ID       string `json:"id,omitempty"`
		Name     string `json:"name,omitempty"`
	}
	_ = json.Unmarshal(raw, &brief)
	return brief, nil
}

func (a *mcpAPI) folders(plan func(revision uint64) (method, path string, body map[string]any)) (any, error) {
	var view struct {
		Revision uint64 `json:"revision"`
	}
	if err := a.get("/api/v1/folders", &view); err != nil {
		return nil, err
	}
	method, path, body := plan(view.Revision)
	body["expectedRevision"] = view.Revision
	return a.changed(method, "/api/v1/folders"+path, a.operation(body), nil)
}

func mcpLibraryTool(a *mcpAPI, in mcpArgs) (any, error) {
	switch action := in.or("action", "get"); action {
	case "get":
		lib, err := a.library()
		if err != nil {
			return nil, err
		}
		live := func(records []mcpRecord) []string {
			out := []string{}
			for _, r := range records {
				if len(r.Archived) == 0 || string(r.Archived) == "null" {
					out = append(out, r.Name)
				}
			}
			return out
		}
		return map[string]any{"revision": lib.Revision, "printers": live(lib.printers()), "filaments": live(lib.Filaments), "processes": live(lib.Processes)}, nil
	case "folders":
		return a.pass("GET", "/api/v1/folders", nil)
	case "create_folder":
		if err := in.need("name"); err != nil {
			return nil, err
		}
		id := "mcp-" + randomText(12)
		out, err := a.folders(func(uint64) (string, string, map[string]any) {
			body := map[string]any{"id": id, "name": in.text("name")}
			if in.has("parent") {
				body["parentId"] = in.text("parent")
			}
			return "POST", "", body
		})
		if err != nil {
			return nil, err
		}
		return map[string]any{"id": id, "result": out}, nil
	case "rename_folder", "delete_folder":
		if err := in.need("id"); err != nil {
			return nil, err
		}
		if action == "delete_folder" {
			if err := in.confirmed("deleting a folder"); err != nil {
				return nil, err
			}
		}
		return a.folders(func(uint64) (string, string, map[string]any) {
			path := "/" + url.PathEscape(in.text("id"))
			if action == "delete_folder" {
				return "POST", path + "/delete", map[string]any{}
			}
			return "PATCH", path, map[string]any{"name": in.text("name")}
		})
	case "import_url":
		if err := in.need("url"); err != nil {
			return nil, err
		}
		files, err := a.importURL(in)
		if err != nil {
			return nil, err
		}
		return map[string]any{"files": files, "next": "slice_model or workspace add with the sha256 and filename"}, nil
	case "import":
		return a.importProfiles(in)
	case "export":
		return a.exportProfiles(in)
	case "add_printer", "add_filament":
		return a.addCatalog(in, strings.TrimPrefix(action, "add_"))
	default:
		return a.editRecord(in, action)
	}
}

func (a *mcpAPI) importProfiles(in mcpArgs) (any, error) {
	name, raw := filepath.Base(in.or("filename", "profile.json")), []byte(nil)
	var err error
	if text := in.text("content_base64"); text != "" {
		raw, err = base64.StdEncoding.DecodeString(text)
	} else if in.has("file_path") || in.has("sha256") {
		f, given, failed := a.contents(in)
		if failed != nil {
			return nil, failed
		}
		defer f.Close()
		if given != "." {
			name = given
		}
		raw, err = io.ReadAll(f)
	} else {
		next := "pass file_path"
		if !a.offers() {
			next = mcpRemoteFiles
		}
		return nil, mcpBad("argument_missing", next, "import needs a profile file")
	}
	if err != nil {
		return nil, mcpBad("file_unreadable", "check the file", "%v", err)
	}
	var form bytes.Buffer
	w := multipart.NewWriter(&form)
	part, _ := w.CreateFormFile("file", name)
	part.Write(raw)
	w.Close()
	var reply struct {
		Rows     []importRow `json:"rows"`
		Projects []any       `json:"projects"`
	}
	if err := a.do("POST", "/api/v1/library/import", mcpUpload{&form, w.FormDataContentType()}, nil, &reply); err != nil {
		return nil, err
	}
	rows, records := []map[string]any{}, []importRecord{}
	for _, r := range reply.Rows {
		row := map[string]any{"name": r.Name, "type": r.Type, "status": r.Status}
		if r.Note != "" {
			row["note"] = r.Note
		}
		if len(r.Matches) > 0 {
			row["already_in_library"] = len(r.Matches)
		} else if len(r.Record) > 0 && string(r.Record) != "null" {
			records = append(records, r.importRecord)
		}
		rows = append(rows, row)
	}
	out := map[string]any{"profiles": rows, "new": len(records)}
	if len(reply.Projects) > 0 {
		out["projects"] = len(reply.Projects)
	}
	if !in.on("confirm") || len(records) == 0 {
		if len(records) > 0 {
			out["next"] = "call again with confirm=true to add the new profiles"
		}
		return out, nil
	}
	var fixed struct {
		Records  []importRecord `json:"records"`
		Problems []string       `json:"problems"`
	}
	if err := a.do("POST", "/api/v1/library/import/resolve", records, nil, &fixed); err != nil {
		return nil, err
	}
	if err := a.editLibrary(func(doc map[string]json.RawMessage) error {
		for _, r := range fixed.Records {
			if err := mcpPutRecord(doc, r.Kind, r.Record); err != nil {
				return err
			}
		}
		return nil
	}); err != nil {
		return nil, err
	}
	out["added"] = len(fixed.Records)
	if len(fixed.Problems) > 0 {
		out["problems"] = fixed.Problems
	}
	return out, nil
}

func (a *mcpAPI) exportProfiles(in mcpArgs) (any, error) {
	if err := in.need("kind", "name"); err != nil {
		return nil, err
	}
	lib, err := a.library()
	if err != nil {
		return nil, err
	}
	kind := in.text("kind")
	records := map[string][]mcpRecord{"printer": lib.printers(), "filament": lib.Filaments, "process": lib.Processes}[kind]
	id, err := mcpRecordID(kind, in.text("name"), records)
	if err != nil {
		return nil, err
	}
	target := map[string]string{"kind": kind, "id": id}
	if in.text("printer") != "" {
		if target["printer"], err = mcpRecordID("printer", in.text("printer"), lib.printers()); err != nil {
			return nil, err
		}
	} else if kind != "printer" && len(lib.Printers) > 0 {
		target["printer"] = lib.Printers[0].ID
	}
	var raw bytes.Buffer
	if err := a.do("POST", "/api/v1/library/export", map[string]any{"kind": "preset", "targets": []any{target}, "printer": target["printer"]}, nil, &raw); err != nil {
		return nil, err
	}
	if path := in.text("output_path"); path != "" {
		if err := mcpSave(path, &raw); err != nil {
			return nil, err
		}
		return map[string]any{"path": path}, nil
	}
	if in.on("verbose") {
		return json.RawMessage(raw.Bytes()), nil
	}
	var profile map[string]json.RawMessage
	_ = json.Unmarshal(raw.Bytes(), &profile)
	return map[string]any{"name": stringValue(profile["name"]), "settings": len(profile), "bytes": raw.Len(), "next": "verbose=true returns the whole Orca profile"}, nil
}

var mcpKinds = map[string]string{"printer": "printers", "filament": "filaments", "process": "processes"}

func mcpPutRecord(doc map[string]json.RawMessage, kind string, record json.RawMessage) error {
	key := mcpKinds[kind]
	if key == "" {
		return mcpBad("argument_invalid", "kind is printer, filament or process", "unknown profile kind %q", kind)
	}
	var list []json.RawMessage
	_ = json.Unmarshal(doc[key], &list)
	id := mcpField(record, "id")
	at := slices.IndexFunc(list, func(r json.RawMessage) bool { return mcpField(r, "id") == id })
	if at < 0 {
		list = append(list, record)
	} else {
		var old, next map[string]json.RawMessage
		_ = json.Unmarshal(list[at], &old)
		_ = json.Unmarshal(record, &next)
		for k, v := range next {
			if string(v) == "null" {
				delete(old, k)
			} else {
				old[k] = v
			}
		}
		list[at], _ = json.Marshal(old)
	}
	doc[key], _ = json.Marshal(list)
	return nil
}

func mcpField(raw json.RawMessage, name string) string {
	var fields map[string]json.RawMessage
	_ = json.Unmarshal(raw, &fields)
	return stringValue(fields[name])
}

func (a *mcpAPI) editLibrary(edit func(doc map[string]json.RawMessage) error) error {
	for attempt := 0; ; attempt++ {
		var reply struct {
			Document map[string]json.RawMessage `json:"document"`
		}
		if err := a.get("/api/v1/library", &reply); err != nil {
			return err
		}
		var revision uint64
		_ = json.Unmarshal(reply.Document["revision"], &revision)
		if err := edit(reply.Document); err != nil {
			return err
		}
		err := a.do("PUT", "/api/v1/library", a.operation(map[string]any{"expectedRevision": revision, "document": reply.Document}), nil, nil)
		if err == nil || attempt > 2 || mcpProblemOf(err).Code != "revision_conflict" {
			a.forget()
			return err
		}
	}
}

func (a *mcpAPI) addCatalog(in mcpArgs, kind string) (any, error) {
	if err := in.need("name"); err != nil {
		return nil, err
	}
	var catalog struct {
		Catalog []resolve.CatalogEntry `json:"catalog"`
	}
	if err := a.get("/api/v1/"+mcpKinds[kind], &catalog); err != nil {
		return nil, err
	}
	ids, names := []string{}, map[string]string{}
	for _, e := range catalog.Catalog {
		ids = append(ids, e.ID)
		names[e.ID] = e.ID
	}
	product, err := matchName("bundled "+kind, in.text("name"), ids, names, true)
	if next := "list_profiles kind=" + mcpKinds[kind] + " query=..."; err != nil {
		return nil, mcpNear(err, kind+"_unknown", next)
	} else if product == "" {
		return nil, mcpMissing(kind+"_unknown", next, in.text("name"), fmt.Sprintf("no bundled %s matches %q", kind, in.text("name")), ids)
	}
	id := "profile:" + randomText(12)
	record := map[string]any{"id": id, "name": in.or("as", product), "revision": 0}
	if kind == "filament" {
		record["product"] = product
	} else if err := a.printerRecord(in, product, record); err != nil {
		return nil, err
	}
	raw, _ := json.Marshal(record)
	if err := a.editLibrary(func(doc map[string]json.RawMessage) error { return mcpPutRecord(doc, kind, raw) }); err != nil {
		return nil, err
	}
	next := "list_printers"
	if kind == "printer" {
		next = "printer_manage action=save connects it"
	}
	return map[string]any{"id": id, "name": record["name"], "from": product, "next": next}, nil
}

func (a *mcpAPI) printerRecord(in mcpArgs, product string, record map[string]any) error {
	var line struct {
		Vendor   string `json:"vendor"`
		Variants []struct {
			ID        string `json:"id"`
			Nozzle    string `json:"nozzle"`
			Extruders int    `json:"extruders"`
		} `json:"variants"`
	}
	if err := a.get("/api/v1/catalog/printers/"+url.PathEscape(product), &line); err != nil {
		return err
	}
	size, sizes := in.or("nozzle", "0.4"), []string{}
	for _, v := range line.Variants {
		sizes = append(sizes, v.Nozzle)
		if v.Nozzle != size && len(line.Variants) > 1 {
			continue
		}
		diameter, _ := strconv.ParseFloat(v.Nozzle, 64)
		nozzles := make([]map[string]any, max(1, v.Extruders))
		for i := range nozzles {
			nozzles[i] = map[string]any{"variant": v.ID, "diameter": diameter}
		}
		record["vendor"], record["model"], record["nozzles"] = line.Vendor, product, nozzles
		lib, err := a.library()
		if err != nil {
			return err
		}
		picks := in.list("filaments")
		slots := []map[string]any{}
		for i := range max(1, len(picks), len(nozzles)) {
			slot := map[string]any{"id": "slot:" + randomText(12), "filament": ""}
			if i < len(picks) {
				if slot["filament"], err = mcpRecordID("filament", picks[i], lib.Filaments); err != nil {
					problem := *mcpProblemOf(err)
					problem.Next = "library action=add_filament first"
					return &problem
				}
			}
			slots = append(slots, slot)
		}
		record["slots"] = slots
		return nil
	}
	return &mcpProblem{Message: fmt.Sprintf("%s has no %s mm nozzle", product, size), Code: "nozzle_unknown", Known: sizes, Next: "call again with a known nozzle"}
}

func (a *mcpAPI) editRecord(in mcpArgs, action string) (any, error) {
	if err := in.need("kind", "name"); err != nil {
		return nil, err
	}
	lib, err := a.library()
	if err != nil {
		return nil, err
	}
	kind := in.text("kind")
	records := slices.Clone(map[string][]mcpRecord{"printer": lib.printers(), "filament": lib.Filaments, "process": lib.Processes}[kind])
	if action == "restore" {
		for i := range records {
			records[i].Archived = nil
		}
	}
	id, err := mcpRecordID(kind, in.text("name"), records)
	if err != nil {
		return nil, err
	}
	fields := map[string]json.RawMessage{}
	switch action {
	case "archive":
		if err := in.confirmed("removing a profile"); err != nil {
			return nil, err
		}
		fields["archived"], _ = json.Marshal(resolve.ArchivedMark{At: float64(time.Now().UnixMilli()), OperationID: "mcp-" + randomText(12)})
	case "restore":
		fields["archived"] = json.RawMessage("null")
	case "record":
	default:
		if err := in.need("fields"); err != nil {
			return nil, err
		}
		_ = json.Unmarshal(in["fields"], &fields)
	}
	fields["id"], _ = json.Marshal(id)
	raw, _ := json.Marshal(fields)
	var after json.RawMessage
	read := func(doc map[string]json.RawMessage) {
		var list []json.RawMessage
		_ = json.Unmarshal(doc[mcpKinds[kind]], &list)
		for _, r := range list {
			if mcpField(r, "id") == id {
				after = r
			}
		}
	}
	if action == "record" {
		var reply struct {
			Document map[string]json.RawMessage `json:"document"`
		}
		err := a.get("/api/v1/library", &reply)
		read(reply.Document)
		return after, err
	}
	if err := a.editLibrary(func(doc map[string]json.RawMessage) error {
		err := mcpPutRecord(doc, kind, raw)
		read(doc)
		return err
	}); err != nil {
		return nil, err
	}
	return after, nil
}

func mcpListProfiles(a *mcpAPI, in mcpArgs) (any, error) {
	kind, words := in.text("kind"), strings.Fields(strings.ToLower(in.text("query")))
	limit := max(1, min(in.whole("limit", 25), 500))
	fits := func(text string) bool {
		text = strings.ToLower(text)
		return !slices.ContainsFunc(words, func(w string) bool { return !strings.Contains(text, w) })
	}
	switch kind {
	case "methods":
		printer := in.text("printer")
		if conn, _ := a.connections(); printer != "" {
			if c, _ := a.match(printer, conn); c != nil && c.Printer != "" {
				printer = c.Printer
			}
		}
		return a.pass("GET", "/api/v1/methods"+mcpQuery("printer", printer), nil)
	case "settings":
		options, err := a.options()
		if err != nil {
			return nil, err
		}
		type option struct {
			Key     string   `json:"key"`
			Label   string   `json:"label,omitempty"`
			Type    string   `json:"type,omitempty"`
			Default any      `json:"default,omitempty"`
			Values  []string `json:"values,omitempty"`
			rank    int
		}
		hits, names := []option{}, []string{}
		for key, o := range options {
			names = append(names, key)
			if text := key + " " + strings.ReplaceAll(key, "_", " ") + " " + o.Label; fits(text + " " + o.Category + " " + strings.Join(slices.Concat(o.EnumValues, o.EnumLabels), " ")) {
				hits = append(hits, option{key, o.Label, o.Type, o.Default, o.EnumValues, boolInt(!fits(text))*1000 + len(key)})
			}
		}
		slices.SortFunc(hits, func(a, b option) int { return cmp.Or(cmp.Compare(a.rank, b.rank), strings.Compare(a.Key, b.Key)) })
		out := map[string]any{"settings": hits[:min(limit, len(hits))], "total": len(hits)}
		slices.Sort(names)
		if near := closestKeys(strings.ReplaceAll(strings.TrimSpace(in.text("query")), " ", "_"), names, 5); len(hits) == 0 && len(near) > 0 {
			out["suggestions"] = near
		}
		return out, nil
	}
	var reply struct {
		Catalog []resolve.CatalogEntry `json:"catalog"`
	}
	var lib *mcpLibrary
	if err := mcpTogether(func() error { return a.get("/api/v1/"+kind, &reply) }, func() (err error) { lib, err = a.library(); return }); err != nil {
		return nil, err
	}
	own, every := []string{}, []string{}
	for _, r := range map[string][]mcpRecord{"printers": lib.printers(), "filaments": lib.Filaments, "processes": lib.Processes}[kind] {
		if len(r.Archived) > 0 && string(r.Archived) != "null" {
			continue
		}
		every = append(every, r.Name)
		if fits(r.Name + " " + r.Product + " " + r.ID) {
			own = append(own, r.Name)
		}
	}
	bundled, total := []string{}, 0
	for _, e := range reply.Catalog {
		every = append(every, e.ID)
		if !fits(e.ID + " " + e.Vendor + " " + e.Brand + " " + e.Type) {
			continue
		}
		if total++; len(bundled) < limit {
			bundled = append(bundled, e.ID)
		}
	}
	out := map[string]any{"library": own, "bundled": bundled, "bundled_total": total}
	if total > len(bundled) {
		out["next"] = "narrow it with query, or raise limit"
	}
	if near := cli.Closest(in.text("query"), every, 5); total+len(own) == 0 && len(near) > 0 {
		out["suggestions"] = near
	}
	if kind == "printers" && total > 0 {
		out["note"] = "to slice for a bundled printer add its nozzle, like \"" + bundled[0] + " 0.4 nozzle\""
	}
	return out, nil
}

type mcpResolved struct {
	Values map[string]json.RawMessage `json:"values"`
	Status struct {
		OK      bool   `json:"ok"`
		Message string `json:"message"`
	} `json:"status"`
}

type mcpAnswer struct {
	Printer   mcpResolved   `json:"printer"`
	Print     mcpResolved   `json:"print"`
	Filaments []mcpResolved `json:"filaments"`
}

func (a *mcpAPI) resolve(in mcpArgs, process map[string]any) (*mcpAnswer, error) {
	lib, err := a.library()
	if err != nil {
		return nil, err
	}
	id := ""
	if list, err := a.connections(); err == nil {
		if c, _ := a.match(in.text("printer"), list); c != nil {
			id = c.Printer
		}
	}
	if id == "" {
		if id, err = mcpRecordID("printer", in.text("printer"), lib.printers()); err != nil {
			return nil, err
		}
	}
	body := map[string]any{"printer": id, "project": map[string]any{"process": process}}
	for _, p := range lib.Printers {
		if p.ID != id {
			continue
		}
		filaments, slots := []string{}, []string{}
		body["print"] = p.Process
		for _, s := range p.Slots {
			filaments, slots = append(filaments, s.Filament), append(slots, s.ID)
		}
		body["filaments"], body["slots"] = filaments, slots
	}
	if name := in.text("process"); name != "" {
		if body["print"], err = mcpRecordID("process", name, lib.Processes); err != nil {
			return nil, err
		}
	} else if body["print"] == "" && len(lib.Processes) > 0 {
		body["print"] = lib.Processes[0].ID
	}
	if names := in.list("filaments"); len(names) > 0 {
		ids := []string{}
		for _, name := range names {
			f, err := mcpRecordID("filament", name, lib.Filaments)
			if err != nil {
				return nil, err
			}
			ids = append(ids, f)
		}
		body["filaments"], body["slots"] = ids, make([]string, len(ids))
	}
	reply := &mcpAnswer{}
	return reply, a.do("POST", "/api/v1/resolve", body, nil, reply)
}

var mcpUsualKeys = []string{"layer_height", "initial_layer_print_height", "wall_loops", "top_shell_layers", "bottom_shell_layers", "sparse_infill_density", "sparse_infill_pattern", "enable_support", "support_type", "brim_type", "brim_width",
	"outer_wall_speed", "inner_wall_speed", "sparse_infill_speed", "nonplanar_mode", "nonplanar_head", "nozzle_temperature", "nozzle_temperature_initial_layer", "hot_plate_temp", "textured_plate_temp", "filament_type", "filament_max_volumetric_speed", "filament_flow_ratio",
	"nozzle_diameter", "printable_height", "gcode_flavor", "retraction_length"}

func mcpResolveProfiles(a *mcpAPI, in mcpArgs) (any, error) {
	reply, err := a.resolve(in, map[string]any{})
	if err != nil {
		return nil, err
	}
	keys := in.list("keys")
	if len(keys) == 0 {
		keys = mcpUsualKeys
	}
	view := func(r mcpResolved) map[string]any {
		out := map[string]any{}
		if !r.Status.OK && r.Status.Message != "" {
			out["problem"] = r.Status.Message
		}
		for _, key := range keys {
			if v, ok := r.Values[key]; ok {
				out[key] = v
			}
		}
		if in.on("verbose") {
			for key, v := range r.Values {
				out[key] = v
			}
		}
		return out
	}
	out := map[string]any{"printer": view(reply.Printer), "process": view(reply.Print)}
	filaments := []any{}
	for _, f := range reply.Filaments {
		filaments = append(filaments, view(f))
	}
	out["filaments"] = filaments
	return out, nil
}

func mcpSettings(a *mcpAPI, in mcpArgs) (any, error) {
	compact := func(view settingsView) map[string]any {
		values := map[string]any{}
		for key, v := range view.Settings {
			if v.Supported && (in.on("verbose") || !in.has("query") || strings.Contains(key, in.text("query"))) {
				values[key] = v.Value
				if v.LockedBy != "" {
					values[key+" (locked)"] = v.LockedBy
				}
			}
		}
		return map[string]any{"mode": view.Mode, "settings": values, "server": view.Server}
	}
	switch action := in.or("action", "get"); action {
	case "get":
		if in.on("verbose") {
			return a.pass("GET", "/api/v1/settings", nil)
		}
		var view settingsView
		if err := a.get("/api/v1/settings", &view); err != nil {
			return nil, err
		}
		return compact(view), nil
	case "update":
		if err := in.need("values"); err != nil {
			return nil, err
		}
		var values map[string]any
		_ = json.Unmarshal(in["values"], &values)
		var view settingsView
		if err := a.do("PATCH", "/api/v1/settings", values, nil, &view); err != nil {
			return nil, err
		}
		changed, restart := map[string]any{}, []string{}
		for key := range values {
			changed[key] = view.Settings[key].Value
			if view.Settings[key].Pending {
				restart = append(restart, key)
			}
		}
		out := map[string]any{"changed": changed}
		if len(restart) > 0 {
			out["needs_restart"] = restart
		}
		return out, nil
	case "storage":
		return a.pass("GET", "/api/v1/storage", nil)
	case "logs":
		var raw bytes.Buffer
		if err := a.get("/api/v1/logs"+mcpQuery("lines", strconv.Itoa(max(1, min(in.whole("lines", 50), 2000)))), &raw); err != nil {
			return nil, err
		}
		lines, query := []string{}, strings.ToLower(in.text("query"))
		for _, line := range strings.Split(strings.TrimSpace(raw.String()), "\n") {
			if strings.Contains(strings.ToLower(line), query) {
				lines = append(lines, line[:min(len(line), 400)])
			}
		}
		return strings.Join(lines, "\n"), nil
	case "clear_caches", "clear_jobs":
		if err := in.confirmed("clearing storage"); err != nil {
			return nil, err
		}
		return a.pass("DELETE", "/api/v1/storage/"+strings.TrimPrefix(action, "clear_"), nil)
	}
	return nil, nil
}

func mcpTokens(a *mcpAPI, in mcpArgs) (any, error) {
	switch in.or("action", "list") {
	case "create":
		if err := in.need("name", "scopes"); err != nil {
			return nil, err
		}
		body := in.pick("name", "scopes")
		return a.pass("POST", "/api/v1/tokens", body)
	case "revoke":
		if err := in.need("id"); err != nil {
			return nil, err
		}
		if err := in.confirmed("revoking a token"); err != nil {
			return nil, err
		}
		return a.pass("DELETE", "/api/v1/tokens/"+url.PathEscape(in.text("id")), nil)
	}
	return a.pass("GET", "/api/v1/tokens", nil)
}

func mcpStatus(a *mcpAPI, in mcpArgs) (any, error) {
	var health, about map[string]any
	if err := mcpTogether(func() error { return a.get("/api/healthz", &health) }, func() error { return a.get("/api/about", &about) }); err != nil {
		return nil, err
	}
	if in.on("verbose") {
		return map[string]any{"health": health, "about": about}, nil
	}
	out := map[string]any{}
	if a.host == nil {
		out["url"] = a.base
	}
	for _, key := range []string{"status", "engine_state", "reason", "queued", "running", "max_concurrency", "access_tokens", "access_required"} {
		if v := health[key]; v != nil && v != "" {
			out[key] = v
		}
	}
	for _, key := range []string{"version", "revision"} {
		if v := about[key]; v != nil && v != "" {
			out[key] = v
		}
	}
	return out, nil
}

var (
	mcpHarmless = regexp.MustCompile(`^(POST /api/print-queue|(PATCH|DELETE) /api/print-queue/[^/]+|(PUT|DELETE) /api/printer-slots/[^/]+/[^/]+|POST /api/printer-connections/[^/]+/(ams|tray)|POST /api/jobs/[^/]+/send/cancel)$`)
	mcpErasing  = regexp.MustCompile(`^(DELETE /.*|POST /api/(backup|dev/reset|projects/[^/]+/archive|folders/[^/]+/delete))$`)
)

func mcpNeedsConsent(method, path string, body json.RawMessage) string {
	u, err := url.Parse(path)
	if err != nil || method == "GET" {
		return ""
	}
	canonicalAPIPath(u)
	r := &http.Request{Method: method, URL: u, Header: http.Header{}}
	plain, ok := scopePath(r)
	route := method + " " + plain
	var send struct {
		DryRun bool `json:"dry_run"`
	}
	_ = json.Unmarshal(body, &send)
	switch {
	case !ok:
		return "that request"
	case mcpHarmless.MatchString(route), send.DryRun && strings.HasPrefix(plain, "/api/jobs/") && strings.HasSuffix(plain, "/send"):
		return ""
	case mcpErasing.MatchString(route):
		return "deleting or replacing data"
	case routeScope(r) == "print":
		return "controlling a printer"
	}
	return ""
}

func mcpAPITool(a *mcpAPI, in mcpArgs) (any, error) {
	path := in.text("path")
	if !strings.HasPrefix(path, "/") || strings.HasPrefix(path, "//") || strings.Contains(path, "\\") {
		return nil, mcpBad("path_invalid", "api path=/openapi.json select=paths", "path starts with one /")
	}
	if !slices.ContainsFunc([]string{"/api/", "/compat/", "/healthz", "/about", "/openapi.json", "/llms.txt", "/.well-known/", "/metrics"}, func(prefix string) bool { return strings.HasPrefix(path, prefix) }) {
		path = "/api/v1" + path
	}
	method := in.or("method", "GET")
	if what := mcpNeedsConsent(method, path, in["body"]); what != "" {
		if err := in.confirmed(what); err != nil {
			return nil, err
		}
	}
	var body any
	if in.has("body") {
		body = mcpUpload{bytes.NewReader(in["body"]), "application/json"}
	} else if in.has("file_path") || in.has("sha256") {
		f, _, err := a.contents(in)
		if err != nil {
			return nil, err
		}
		defer f.Close()
		body = mcpUpload{f, "application/octet-stream"}
	}
	target := in.text("output_path")
	if target != "" && method != "GET" {
		return nil, mcpBad("argument_invalid", "leave out output_path", "output_path only works with GET")
	}
	headers := map[string]string{}
	_ = json.Unmarshal(in["headers"], &headers)
	resp, stop, err := a.streamed(method, path, body, headers)
	if err != nil {
		return nil, err
	}
	defer stop()
	if target != "" {
		if err := mcpSave(target, resp.Body); err != nil {
			return nil, err
		}
		info, err := os.Stat(target)
		if err != nil {
			return nil, err
		}
		return map[string]any{"path": target, "bytes": info.Size()}, nil
	}
	limit := max(1, min(in.whole("max_bytes", 20000), 2<<20))
	raw, err := io.ReadAll(io.LimitReader(resp.Body, 32<<20))
	if err != nil {
		return nil, err
	}
	kind := resp.Header.Get("Content-Type")
	if len(raw) == 0 {
		return map[string]any{"ok": true, "status": resp.StatusCode}, nil
	}
	if strings.HasPrefix(kind, "image/") && len(raw) < 8<<20 {
		return mcpCallResult{Content: []mcpContent{mcpImage(raw, strings.SplitN(kind, ";", 2)[0])}}, nil
	}
	if path := in.text("select"); path != "" && json.Valid(raw) {
		if raw, err = mcpSelect(raw, path); err != nil {
			return nil, err
		}
	}
	var compact bytes.Buffer
	if json.Compact(&compact, raw) == nil {
		raw = compact.Bytes()
	} else if strings.HasPrefix(kind, "application/octet-stream") || strings.HasPrefix(kind, "application/zip") {
		return map[string]any{"bytes": len(raw), "content_type": kind, "next": "this tool shows text; download_job saves slices, and output_path saves any GET"}, nil
	}
	if len(raw) > limit {
		return fmt.Sprintf("%s\n... cut at %d of %d bytes; narrow it with select, or raise max_bytes%s", strings.ToValidUTF8(string(raw[:limit]), ""), limit, len(raw), mcpKeysOf(raw)), nil
	}
	return string(raw), nil
}

func mcpKeysOf(raw json.RawMessage) string {
	var one map[string]json.RawMessage
	if json.Unmarshal(raw, &one) != nil {
		return ""
	}
	keys := sortedKeys(one)
	return ". Top-level keys: " + strings.Join(keys[:min(len(keys), 40)], ", ")
}

func mcpSelect(raw json.RawMessage, path string) (json.RawMessage, error) {
	parts := strings.Split(path, ".")
	for i := 0; i < len(parts); i++ {
		var one map[string]json.RawMessage
		var list []json.RawMessage
		switch {
		case json.Unmarshal(raw, &one) == nil:
			found := false
			for end := len(parts); end > i; end-- {
				if next, ok := one[strings.Join(parts[i:end], ".")]; ok {
					raw, i, found = next, end-1, true
					break
				}
			}
			if !found {
				keys := sortedKeys(one)
				return nil, &mcpProblem{Message: fmt.Sprintf("there is no %q in the answer", parts[i]), Code: "select_missing", Known: keys[:min(len(keys), 60)], Next: "call again with a known key"}
			}
		case json.Unmarshal(raw, &list) == nil:
			if parts[i] == "*" {
				rest := strings.Join(parts[i+1:], ".")
				if rest != "" {
					for k := range list {
						if next, err := mcpSelect(list[k], rest); err == nil {
							list[k] = next
						} else {
							list[k] = json.RawMessage("null")
						}
					}
				}
				return json.Marshal(list)
			}
			n, err := strconv.Atoi(parts[i])
			if err != nil || n < 0 || n >= len(list) {
				return nil, mcpBad("select_missing", "use an index, or * for every entry", "the answer has a list of %d there", len(list))
			}
			raw = list[n]
		default:
			return nil, mcpBad("select_missing", "shorten select", "there is nothing below %q", parts[i])
		}
	}
	return raw, nil
}

func mcpWorkTools() []mcpTool {
	verbose := arg("verbose", "boolean", "Full answer")
	confirm := arg("confirm", "boolean", "User agreed")
	cleared := arg("bed_cleared", "boolean", "true once the plate is empty; camera_snapshot shows it")
	accept := arg("accept", "strings", "Problem texts the user accepts")
	trays := arg("trays", "object", "{\"1\":\"ams0.2\"}")
	return []mcpTool{
		{"list_profiles", "Find exact names: printers, processes, filaments, slicing methods, or slicer settings with their keys and allowed values.", "read", []mcpArg{
			arg("kind", "string", "What to list", "required", "printers", "processes", "filaments", "methods", "settings"), arg("query", "string", "Words to match"), arg("printer", "string", "Methods this printer can use"), arg("limit", "integer", "Default 25")}, mcpListProfiles},
		{"resolve_profiles", "The settings a slice would really use for a library printer, process and filaments.", "read", []mcpArg{
			arg("printer", "string", "Library printer", "required"), arg("process", "string", "Default: the printer's"), arg("filaments", "strings", "Default: the loaded ones"), arg("keys", "strings", "Default: the usual ones"), verbose}, mcpResolveProfiles},
		{"print_queue", "Prints waiting for a printer: list, add, move, remove or start them.", "danger", []mcpArg{
			arg("action", "string", "Default list", "list", "add", "move", "remove", "start"), arg("id", "string", "Queue item"), arg("job_id", "string", "Slice to add"), arg("print_id", "string", "Earlier print to add"),
			arg("printer", "string", "Empty means any that fits"), arg("before", "string", "Move in front of this item, empty for last"), arg("options", "object", mcpSendOptions), cleared, accept, trays, confirm, verbose}, mcpQueue},
		{"reprints", "Earlier prints: list them, check which printers fit, or print one again.", "danger", []mcpArg{
			arg("action", "string", "Default list", "list", "check", "thumbnail", "start"), arg("print_id", "string", "Id from list"), arg("printer", "string", "Printer name or id"), arg("limit", "integer", "Default 10"), arg("offset", "integer", "Skip this many"), cleared, accept, trays, confirm, verbose}, mcpReprints},
		{"projects", "Saved projects: list, read, slice, rename, copy, trash, and their version history.", "danger", []mcpArg{
			arg("action", "string", "Default list", "list", "get", "slice", "versions", "layers", "seal", "attach_slice", "open_slice", "rename", "duplicate", "move", "archive", "restore"), arg("project", "string", "Id or name"), arg("query", "string", "Name filter"), arg("name", "string", "New name"),
			arg("version", "integer", "Number from versions"), arg("job_id", "string", "Slice to attach"), arg("folder", "string", "Folder id, empty for none"), arg("archived", "boolean", "List the trash"), arg("limit", "integer", "Default 20"), arg("wait_seconds", "integer", "0-55, default 25"), confirm, verbose}, mcpProjects},
		{"workspace", "Read, edit or slice a saved project by name or ID.", "danger", []mcpArg{
			arg("action", "string", "Default get", "get", "edit", "open", "slice"), arg("project", "string", "Project name or ID"),
			arg("edits", "objects", mcpEditText), arg("take_over", "boolean", "Edit although someone has it open; ask first"), arg("wait_seconds", "integer", "0-55, default 25"), verbose}, mcpWorkspace},
		{"library", "Profiles and folders: add printers and filaments, change, import, export or remove profiles, fetch models from a link.", "danger", []mcpArg{
			arg("action", "string", "Default get", "get", "add_printer", "add_filament", "record", "update", "archive", "restore", "import", "export", "import_url", "folders", "create_folder", "rename_folder", "delete_folder"),
			arg("kind", "string", "Profile type", "printer", "filament", "process"), arg("name", "string", "Profile, bundled product or folder name"), arg("as", "string", "Own name for an added profile"), arg("nozzle", "string", "Default 0.4"), arg("filaments", "strings", "Slots of an added printer"),
			arg("fields", "object", "Record fields to change; record shows them"), arg("printer", "string", "Export for this printer"), arg("url", "string", "Model page or file"), arg("id", "string", "Folder id"), arg("parent", "string", "Folder id"),
			arg("file_path", "string", "Profile to import", "files"), arg("sha256", "string", "Or one already sent to /api/v1/files"), arg("content_base64", "string", "Or its bytes"), arg("filename", "string", "Needed with sha256 and content_base64"), arg("output_path", "string", "Where to export", "files"), confirm, verbose}, mcpLibraryTool},
		{"settings", "Server settings, disk usage and logs.", "danger", []mcpArg{
			arg("action", "string", "Default get", "get", "update", "storage", "logs", "clear_caches", "clear_jobs"), arg("values", "object", "Like {\"max_jobs\":2}"), arg("lines", "integer", "Log lines, default 50"), arg("query", "string", "Filter"), confirm, verbose}, mcpSettings},
		{"tokens", "Access tokens: list, create or revoke. Admin only.", "danger", []mcpArg{
			arg("action", "string", "Default list", "list", "create", "revoke"), arg("name", "string", "Name for a new token"), arg("scopes", "strings", "read, slice, print, admin"), arg("id", "string", "Token to revoke"), confirm}, mcpTokens},
		{"status", "Server version, engine health and load.", "read", []mcpArg{verbose}, mcpStatus},
		{"api", "Any other endpoint of the HTTP API. api path=/openapi.json select=paths lists them.", "danger", []mcpArg{
			arg("path", "string", "Like /projects", "required"), arg("method", "string", "Default GET", "GET", "POST", "PUT", "PATCH", "DELETE"), arg("body", "json", "JSON to send"), arg("file_path", "string", "Local file to send as the body", "files"), arg("sha256", "string", "Or one already sent to /api/v1/files"), arg("headers", "object", "Extra headers"),
			arg("select", "string", "Part of the answer, like settings.max_jobs or 0.id or *.name"), arg("max_bytes", "integer", "Default 20000"), arg("output_path", "string", "Save the answer here instead", "files"), arg("confirm", "boolean", "User agreed; needed to control a printer or delete data")}, mcpAPITool},
	}
}

func mcpTools() []mcpTool {
	return slices.Concat(mcpPrinterTools(), mcpSliceTools(), mcpWorkTools())
}
