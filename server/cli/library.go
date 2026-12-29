package cli

import (
	"bytes"
	"cmp"
	"encoding/json"
	"errors"
	"fmt"
	"mime"
	"mime/multipart"
	"net/url"
	"os"
	"path/filepath"
	"slices"
	"strings"
	"time"
)

func (c *call) version(path string, pick func(id string) bool, body func(revision uint64) any) error {
	var history struct {
		Versions []struct {
			ID       json.Number `json:"id"`
			Revision uint64      `json:"revision"`
		} `json:"versions"`
	}
	if _, err := c.Do("GET", "/api/v1/versions/"+esc(c.args[0]), nil, nil, &history); err != nil {
		return err
	}
	for _, v := range history.Versions {
		if pick(v.ID.String()) {
			return c.editing(func() error { return c.show("POST", path, body(v.Revision)) })
		}
	}
	return &Error{Exit: ExitNotFound, Code: "version_missing", Message: "couldn't find that project version"}
}

func (c *call) editing(write func() error) error {
	session := "cli-" + randomHex()
	headers := map[string]string{"X-Orca-Session": session}
	for k, v := range c.Headers {
		headers[k] = v
	}
	c.Headers = headers
	if c.on("take") && !c.dry {
		path := "/api/v1/project-leases/" + esc(c.args[0])
		if _, err := c.Do("POST", path, map[string]any{"session": session, "label": "pancake CLI", "take": true}, nil, nil); err != nil {
			return err
		}
		defer c.Do("POST", path+"/release", map[string]any{"session": session}, nil, nil)
	}
	return write()
}

func (c *call) project(action string, fields map[string]any) error {
	return c.editing(func() error { return c.changeProject(action, fields) })
}

func (c *call) changeProject(action string, fields map[string]any) error {
	id := c.args[0]
	path := "/api/v1/projects/" + esc(id)
	var record struct {
		Meta struct {
			Revision uint64 `json:"revision"`
			Name     string `json:"name"`
		} `json:"meta"`
	}
	if _, err := c.Do("GET", path+"?archived=1", nil, nil, &record); err != nil {
		return err
	}
	fields["operationId"], fields["expectedRevision"] = "cli-"+randomID(), record.Meta.Revision
	if action == "duplicate" && fields["name"] == "" {
		fields["name"] = record.Meta.Name + " copy"
	}
	return c.show("POST", path+"/"+action, fields)
}

func (c *call) saveProject() error {
	raw, err := c.data(`@project.json`)
	if err != nil {
		return err
	}
	path := "/api/v1/projects/" + esc(c.args[0])
	var stored struct {
		Meta struct {
			Revision uint64 `json:"revision"`
		} `json:"meta"`
	}
	var e *Error
	if _, err := c.Do("GET", path, nil, nil, &stored); err != nil && !(errors.As(err, &e) && e.Status == 404) {
		return err
	}
	return c.editing(func() error {
		return c.show("PUT", path, map[string]any{"operationId": "cli-" + randomID(), "expectedRevision": stored.Meta.Revision, "record": raw})
	})
}

func (c *call) folder(path string, fields map[string]any) error {
	var list struct {
		Revision uint64 `json:"revision"`
		Folders  []struct {
			ID   string `json:"id"`
			Name string `json:"name"`
		} `json:"folders"`
	}
	if _, err := c.Do("GET", "/api/v1/folders", nil, nil, &list); err != nil {
		return err
	}
	pick := func(query string) string {
		for _, f := range list.Folders {
			if f.ID == query || strings.EqualFold(f.Name, query) {
				return f.ID
			}
		}
		return query
	}
	for _, key := range []string{"parentId", "folderId"} {
		if v, ok := fields[key].(string); ok && v != "" {
			fields[key] = pick(v)
		}
	}
	method := "POST"
	if strings.Contains(path, "{id}") {
		path = strings.Replace(path, "{id}", esc(pick(c.args[0])), 1)
		if !strings.HasSuffix(path, "/delete") {
			method = "PATCH"
		}
	}
	fields["operationId"], fields["expectedRevision"] = "cli-"+randomID(), list.Revision
	return c.show(method, "/api/v1/folders"+path, fields)
}

func (c *call) multipart(paths []string) (Body, error) {
	var buf bytes.Buffer
	form := multipart.NewWriter(&buf)
	for _, path := range paths {
		raw, err := os.ReadFile(path)
		if err != nil {
			return Body{}, err
		}
		part, err := form.CreateFormFile("file", filepath.Base(path))
		if err != nil {
			return Body{}, err
		}
		part.Write(raw)
	}
	form.Close()
	return Body{ContentType: form.FormDataContentType(), Size: int64(buf.Len()), Reader: bytes.NewReader(buf.Bytes())}, nil
}

type libraryRecord struct {
	Kind            string          `json:"kind,omitempty"`
	Record          json.RawMessage `json:"record,omitempty"`
	SourceIDs       []string        `json:"sourceIds,omitempty"`
	ExportedPrinter bool            `json:"exportedPrinter,omitempty"`
	Status          string          `json:"status,omitempty"`
}

func (c *call) importLibrary() error {
	dry := c.dry
	c.dry, c.DryRun = false, nil
	body, err := c.multipart(c.args)
	if err != nil {
		return err
	}
	var raw json.RawMessage
	if _, err := c.Do("POST", "/api/v1/library/import", body, nil, &raw); err != nil {
		return err
	}
	if !c.on("save") || dry {
		c.view(raw, "rows|name|status kind name file note")
		return nil
	}
	var plan struct {
		Rows []libraryRecord `json:"rows"`
	}
	if err := json.Unmarshal(raw, &plan); err != nil {
		return err
	}
	stored := slices.ContainsFunc(plan.Rows, func(r libraryRecord) bool { return r.Status == "unchanged" })
	records := slices.DeleteFunc(plan.Rows, func(r libraryRecord) bool {
		return r.Status == "skip" || r.Status == "unchanged" || r.Kind == "" || r.Record == nil
	})
	for i := range records {
		records[i].Status = ""
	}
	if len(records) == 0 {
		c.view(raw, "rows|name|status kind name file note")
		if stored {
			return nil
		}
		return &Error{Exit: ExitFailed, Code: "nothing_to_import", Message: "there's no profile to save in those files"}
	}
	if slices.ContainsFunc(records, func(r libraryRecord) bool { return r.ExportedPrinter }) {
		var resolved struct {
			Records []libraryRecord `json:"records"`
		}
		if _, err := c.Do("POST", "/api/v1/library/import/resolve", records, nil, &resolved); err != nil {
			return err
		}
		records = resolved.Records
	}
	return c.commit(records)
}

func (c *call) commit(records []libraryRecord) error {
	var library struct {
		Document map[string]json.RawMessage `json:"document"`
	}
	if _, err := c.Do("GET", "/api/v1/library", nil, nil, &library); err != nil {
		return err
	}
	doc := library.Document
	var revision uint64
	json.Unmarshal(doc["revision"], &revision)
	saved := []map[string]any{}
	for _, r := range records {
		key := libraryKinds[r.Kind]
		var id struct {
			ID   string `json:"id"`
			Name string `json:"name"`
		}
		if json.Unmarshal(r.Record, &id) != nil || id.ID == "" || key == "" {
			return usage("a library record needs a kind (printer, process, filament or calibration) and an id")
		}
		var list []json.RawMessage
		var byID map[string]json.RawMessage
		if json.Unmarshal(doc[key], &byID) == nil && byID != nil {
			byID[id.ID] = r.Record
			doc[key], _ = json.Marshal(byID)
		} else {
			json.Unmarshal(doc[key], &list)
			at := slices.IndexFunc(list, func(raw json.RawMessage) bool {
				var other struct {
					ID string `json:"id"`
				}
				return json.Unmarshal(raw, &other) == nil && other.ID == id.ID
			})
			if at < 0 {
				list = append(list, r.Record)
			} else {
				list[at] = r.Record
			}
			doc[key], _ = json.Marshal(list)
		}
		saved = append(saved, map[string]any{"kind": r.Kind, "id": id.ID, "name": id.Name})
	}
	var answer struct {
		Revision uint64 `json:"revision"`
	}
	if _, err := c.Do("PUT", "/api/v1/library", map[string]any{"operationId": "cli-" + randomID(), "expectedRevision": revision, "document": doc}, nil, &answer); err != nil {
		return err
	}
	raw, err := json.Marshal(map[string]any{"revision": answer.Revision, "saved": saved})
	if err == nil {
		c.view(raw, "saved|id|kind id name")
	}
	return err
}

var libraryKinds = map[string]string{"printer": "printers", "process": "processes", "filament": "filaments", "calibration": "calibrations"}

func (c *call) records(kind string) ([]map[string]any, error) {
	if libraryKinds[kind] == "" {
		return nil, usage("%s takes printer, process, filament or calibration", c.cmd.name)
	}
	var library struct {
		Document map[string]json.RawMessage `json:"document"`
	}
	_, err := c.Do("GET", "/api/v1/library", nil, nil, &library)
	return table(library.Document[libraryKinds[kind]], ""), err
}

func (c *call) getLibrary() error {
	if len(c.args) == 0 {
		return c.get("/library")
	}
	rows, err := c.records(c.args[0])
	if err != nil {
		return err
	}
	var out any = map[string]any{"items": rows}
	if len(c.args) > 1 {
		at := slices.IndexFunc(rows, func(row map[string]any) bool { return row["id"] == c.args[1] || row["name"] == c.args[1] })
		if at < 0 {
			return &Error{Exit: ExitNotFound, Code: "profile_missing", Message: fmt.Sprintf("there's no %s called %q in the library", c.args[0], c.args[1])}
		}
		out = rows[at]
	}
	raw, err := json.Marshal(out)
	if err == nil {
		c.view(raw, map[bool]string{true: "items|id|id name", false: "|id"}[len(c.args) == 1])
	}
	return err
}

func (c *call) deleteLibrary() error {
	rows, err := c.records(c.args[0])
	if err != nil {
		return err
	}
	id := c.args[1]
	for _, row := range rows {
		if row["name"] == id {
			id = fmt.Sprint(row["id"])
		}
	}
	return c.missing(c.show("DELETE", "/api/v1/library/"+libraryKinds[c.args[0]]+"/"+esc(id), nil), "deleting one profile")
}

func (c *call) putLibrary() error {
	raw, err := c.data(`{"name":"My PLA",...}`)
	if err != nil {
		return err
	}
	var next map[string]any
	if json.Unmarshal(raw, &next) != nil || next == nil {
		return usage("--data needs a JSON object")
	}
	rows, err := c.records(c.args[0])
	if err != nil {
		return err
	}
	record := map[string]any{"revision": 1, "id": map[bool]string{true: "calibration:", false: "profile:"}[c.args[0] == "calibration"] + randomHex()}
	for _, row := range rows {
		if next["id"] != nil && row["id"] == next["id"] {
			record = row
		}
	}
	for key, value := range next {
		if record[key] = value; value == nil {
			delete(record, key)
		}
	}
	if raw, err = json.Marshal(record); err != nil {
		return err
	}
	return c.commit([]libraryRecord{{Kind: c.args[0], Record: raw}})
}

func (c *call) archiveLibrary() error {
	rows, err := c.records(c.args[0])
	if err != nil {
		return err
	}
	for _, row := range rows {
		if row["id"] != c.args[1] && row["name"] != c.args[1] {
			continue
		}
		delete(row, "archived")
		if !c.on("restore") {
			row["archived"] = map[string]any{"at": time.Now().UnixMilli(), "operationId": "archive:" + randomID()}
		}
		raw, err := json.Marshal(row)
		if err != nil {
			return err
		}
		return c.commit([]libraryRecord{{Kind: c.args[0], Record: raw}})
	}
	return &Error{Exit: ExitNotFound, Code: "profile_missing", Message: fmt.Sprintf("there's no %s called %q in the library", c.args[0], c.args[1])}
}

func (c *call) catalog(path string) error {
	words := strings.Fields(strings.ToLower(c.str("search")))
	if len(words) == 0 {
		return c.get(path)
	}
	var doc any
	if _, err := c.Do("GET", "/api/v1"+path, nil, nil, &doc); err != nil {
		return err
	}
	limit := cmp.Or(c.num("limit"), 25)
	keep := func(key string, item any) bool {
		text, _ := json.Marshal(item)
		if m, ok := item.(map[string]any); ok {
			if _, option := m["type"]; option && path == "/options" {
				text = []byte(fmt.Sprint(m["label"], " ", m["category"], " ", m["enum_values"], " ", m["enum_labels"]))
			}
		}
		hay := strings.ToLower(key + " " + string(text))
		return !slices.ContainsFunc(words, func(w string) bool { return !strings.Contains(hay, w) })
	}
	var filter func(v any) any
	filter = func(v any) any {
		switch x := v.(type) {
		case []any:
			out := []any{}
			for _, item := range x {
				if len(out) < limit && keep("", item) {
					out = append(out, item)
				}
			}
			return out
		case map[string]any:
			out, items := map[string]any{}, true
			for _, item := range x {
				if _, ok := item.(map[string]any); !ok {
					items = false
				}
			}
			keys := make([]string, 0, len(x))
			for key := range x {
				keys = append(keys, key)
			}
			slices.Sort(keys)
			for _, key := range keys {
				switch item := x[key].(type) {
				case map[string]any:
					if _, record := item["name"]; record || items && path == "/options" {
						if len(out) < limit && keep(key, item) {
							out[key] = item
						}
						continue
					}
					out[key] = filter(item)
				case []any:
					out[key] = filter(item)
				}
			}
			return out
		}
		return v
	}
	if m, ok := doc.(map[string]any); ok && path == "/options" {
		doc = m["options"]
	}
	raw, err := json.Marshal(filter(doc))
	if err == nil {
		c.view(raw, c.cmd.view)
	}
	return err
}

func (c *call) setSettings() error {
	patch := map[string]json.RawMessage{}
	for _, value := range c.args {
		key, text, ok := strings.Cut(value, "=")
		if c.cmd.name == "settings unset" {
			key, text, ok = value, "null", true
		}
		if !ok || key == "" {
			return usage("settings set takes KEY=VALUE")
		}
		patch[key] = json.RawMessage(text)
		if !json.Valid(patch[key]) {
			patch[key], _ = json.Marshal(text)
		}
	}
	var raw json.RawMessage
	if _, err := c.Do("PATCH", "/api/v1/settings", patch, nil, &raw); err != nil {
		return err
	}
	return c.pickSettings(raw, keys(patch))
}

func keys[V any](m map[string]V) []string {
	out := make([]string, 0, len(m))
	for key := range m {
		out = append(out, key)
	}
	slices.Sort(out)
	return out
}

func (c *call) pickSettings(raw json.RawMessage, only []string) error {
	if len(only) == 0 {
		c.view(raw, "settings|value|id value default source")
		return nil
	}
	var view struct {
		Settings map[string]json.RawMessage `json:"settings"`
	}
	if err := json.Unmarshal(raw, &view); err != nil {
		return err
	}
	out := map[string]json.RawMessage{}
	for _, key := range only {
		if view.Settings[key] == nil {
			return &Error{Exit: ExitNotFound, Code: "setting_unknown", Message: fmt.Sprintf("there's no setting called %q; the server has %s", key, strings.Join(keys(view.Settings), ", "))}
		}
		out[key] = view.Settings[key]
	}
	picked, err := json.Marshal(map[string]any{"settings": out})
	if err == nil {
		c.view(picked, "settings|value|id value default source")
	}
	return err
}

func (c *call) getSettings() error {
	var raw json.RawMessage
	if _, err := c.Do("GET", "/api/v1/settings", nil, nil, &raw); err != nil {
		return err
	}
	return c.pickSettings(raw, c.args)
}

func (c *call) restoreBackup() error {
	f, err := os.Open(c.args[0])
	if err != nil {
		return err
	}
	defer f.Close()
	info, err := f.Stat()
	if err != nil {
		return err
	}
	return c.show("POST", "/api/v1/backup", Body{ContentType: "application/zip", Size: info.Size(), Reader: f})
}

func (c *call) patchWorkspace() error {
	raw, err := c.readData(c.str("data"))
	if err != nil {
		return err
	}
	body := map[string]any{}
	if raw != nil && (json.Unmarshal(raw, &body) != nil || body == nil) {
		return usage("--data needs a JSON object")
	}
	for _, key := range []string{"project", "tab"} {
		if c.has(key) {
			body[key] = c.str(key)
		}
	}
	if len(body) == 0 {
		return usage("workspace patch needs --project, --tab or --data")
	}
	return c.show("PATCH", "/api/v1/workspace", body)
}

func (c *call) createToken() error {
	name, scopes := c.str("name"), c.str("scopes")
	if name == "" || scopes == "" {
		return usage("tokens create needs --name NAME and --scopes read,slice,print,admin")
	}
	var raw json.RawMessage
	if _, err := c.Do("POST", "/api/v1/tokens", map[string]any{"name": name, "scopes": strings.Split(scopes, ",")}, nil, &raw); err != nil {
		return err
	}
	if c.json || c.quiet {
		c.view(raw, "")
		return nil
	}
	var made struct {
		Token string `json:"token"`
	}
	if err := json.Unmarshal(raw, &made); err != nil {
		return err
	}
	fmt.Fprintln(c.out, made.Token)
	return nil
}

func (c *call) api() error {
	method, path := strings.ToUpper(c.args[0]), c.args[1]
	if !strings.HasPrefix(path, "/") || strings.HasPrefix(path, "//") {
		return usage("the path starts with one /, such as /printers")
	}
	headers := map[string]string{}
	for _, h := range c.flag["header"] {
		key, value, ok := strings.Cut(h, ":")
		if !ok || strings.TrimSpace(key) == "" {
			return usage("--header takes \"Key: Value\"")
		}
		headers[strings.TrimSpace(key)] = strings.TrimSpace(value)
	}
	if c.has("file") && c.has("data") {
		return usage("use --data or --file, not both")
	}
	var body any
	raw, err := c.readData(c.str("data"))
	if err != nil {
		return err
	}
	if raw != nil {
		body = raw
	}
	if name := c.str("file"); name != "" {
		f, err := os.Open(name)
		if err != nil {
			return err
		}
		defer f.Close()
		info, err := f.Stat()
		if err != nil {
			return err
		}
		body = Body{ContentType: cmp.Or(mime.TypeByExtension(filepath.Ext(name)), "application/octet-stream"), Size: info.Size(), Reader: f}
	}
	if len(headers) > 0 {
		next := map[string]string{}
		for k, v := range c.Headers {
			next[k] = v
		}
		for k, v := range headers {
			next[k] = v
		}
		c.Headers = next
	}
	path = APIPath(path)
	if name := c.str("o"); name != "" {
		if err := c.save(method, path, body, name); err != nil {
			return err
		}
		if c.json {
			c.saved(name, nil)
		}
		return nil
	}
	if c.json || c.quiet || c.tty {
		return c.show(method, path, body)
	}
	_, err = c.Do(method, path, body, nil, c.out)
	return err
}

func query(values map[string]string) string {
	q := url.Values{}
	for key, value := range values {
		if value != "" {
			q.Set(key, value)
		}
	}
	if len(q) == 0 {
		return ""
	}
	return "?" + q.Encode()
}
