package main

import (
	"bytes"
	"context"
	"encoding/json"
	"net/http"
	"net/http/httptest"
	"os"
	"path/filepath"
	"strings"
	"testing"

	"github.com/OrcaSlicer/OrcaSlicer/server/resolve"
)

func apiTestServer(t *testing.T, change func(*Config)) (*Server, http.Handler) {
	t.Helper()
	options, err := cacheJSON(map[string]any{"layer_height": map[string]any{"key": "layer_height", "label": "Layer height", "profile": "process", "default": "0.2"}, "wall_loops": map[string]any{"key": "wall_loops", "label": "Wall loops", "profile": "process", "default": "2"}})
	if err != nil {
		t.Fatal(err)
	}
	if err := configureResolve(options.plain); err != nil {
		t.Fatal(err)
	}
	dir := t.TempDir()
	c := Config{DataDir: filepath.Join(dir, "data"), JobRoot: filepath.Join(dir, "jobs"), Listen: "127.0.0.1:0", Options: options, MaxJobs: 1, MaxQueue: 4, MaxUploadSize: 1 << 20, UploadMinRate: 1, SettingsFile: filepath.Join(dir, "settings.json"), PrinterNetwork: "off"}
	for _, path := range []string{c.DataDir, c.JobRoot} {
		if err := os.MkdirAll(path, 0700); err != nil {
			t.Fatal(err)
		}
	}
	if change != nil {
		change(&c)
	}
	if err := openSettings(&c); err != nil {
		t.Fatal(err)
	}
	c.NativeHealth = newEngineHealth(c)
	empty := func() *strings.Reader {
		return strings.NewReader(`{"schema":"pancake.catalog.v1","version":"test"}` + "\n")
	}
	catalog, err := resolve.LoadCatalog(empty(), empty(), empty())
	if err != nil {
		t.Fatal(err)
	}
	jobs, err := NewJobManager(c)
	if err != nil {
		t.Fatal(err)
	}
	s, handler, stop := newServer(c, jobs, catalog)
	t.Cleanup(func() { stop(context.Background()); jobs.Shutdown() })
	return s, handler
}

func ask(t *testing.T, handler http.Handler, method, path, body, token string) *httptest.ResponseRecorder {
	t.Helper()
	r := httptest.NewRequest(method, path, strings.NewReader(body))
	r.Host, r.RemoteAddr = "127.0.0.1", "127.0.0.1:5555"
	if token != "" {
		r.Header.Set("Authorization", "Bearer "+token)
	}
	w := httptest.NewRecorder()
	handler.ServeHTTP(w, r)
	return w
}

func answer(t *testing.T, w *httptest.ResponseRecorder, status int) map[string]any {
	t.Helper()
	if w.Code != status {
		t.Fatalf("status %d, want %d: %s", w.Code, status, w.Body)
	}
	out := map[string]any{}
	if w.Body.Len() > 0 {
		if err := json.Unmarshal(w.Body.Bytes(), &out); err != nil {
			t.Fatalf("%v: %s", err, w.Body)
		}
	}
	return out
}

func TestEveryAPIRouteIsDocumented(t *testing.T) {
	t.Setenv("PANCAKE_DEV_RESET", "1")
	s, handler := apiTestServer(t, nil)
	documented := map[string]bool{}
	for _, op := range apiOperations() {
		if documented[op.pattern()] {
			t.Errorf("%s is documented twice", op.pattern())
		}
		documented[op.pattern()] = true
		if !s.routes.patterns[op.pattern()] {
			t.Errorf("%s is documented, but nothing serves it", op.pattern())
		}
		if apiSummaries[op.id] == "" {
			t.Errorf("%s has no summary", op.id)
		}
	}
	for pattern := range s.routes.patterns {
		method, path, ok := strings.Cut(pattern, " ")
		if (ok && strings.HasPrefix(path, "/api/") || pattern == mcpPath) && !documented[pattern] {
			t.Errorf("%s %s is served, but not documented", method, path)
		}
	}
	if len(documented) < 150 {
		t.Errorf("only %d operations", len(documented))
	}

	spec := answer(t, ask(t, handler, "GET", "/api/v1/openapi.json", "", ""), 200)
	text := ask(t, handler, "GET", "/api/v1/llms.txt", "", "").Body.String()
	catalog := ask(t, handler, "GET", "/.well-known/api-catalog", "", "").Body.String()
	ids := map[string]bool{}
	for _, op := range apiOperations() {
		if ids[op.id] {
			t.Errorf("operation ID %s is used twice", op.id)
		}
		ids[op.id] = true
		path, _ := spec["paths"].(map[string]any)[op.path].(map[string]any)
		if path == nil || path[op.method] == nil {
			t.Errorf("openapi.json misses %s %s", op.method, op.path)
		}
		address := op.address(httptest.NewRequest("GET", "/api/v1/openapi.json", nil))
		if !strings.Contains(text, strings.ToUpper(op.method)+" "+address) {
			t.Errorf("llms.txt misses %s %s", op.method, op.path)
		}
		if !strings.Contains(catalog, `"`+address+`"`) {
			t.Errorf("api-catalog misses %s", op.path)
		}
	}
	for id := range apiSummaries {
		if !ids[id] {
			t.Errorf("summary for unknown operation %s", id)
		}
	}
	for _, table := range []map[string]bool{keySet(apiParams), keySet(apiStatuses), keySet(requiredParams), keySet(quietSuccess)} {
		for id := range table {
			if !ids[id] {
				t.Errorf("documentation for unknown operation %s", id)
			}
		}
	}
}

func keySet[V any](m map[string]V) map[string]bool {
	out := map[string]bool{}
	for key := range m {
		out[key] = true
	}
	return out
}

func TestOpenAPIReferencesResolve(t *testing.T) {
	_, handler := apiTestServer(t, nil)
	w := ask(t, handler, "GET", "/api/v1/openapi.json", "", "")
	spec := answer(t, w, 200)
	schemas := spec["components"].(map[string]any)["schemas"].(map[string]any)
	var walk func(any)
	walk = func(v any) {
		switch v := v.(type) {
		case []any:
			for _, item := range v {
				walk(item)
			}
		case map[string]any:
			if ref, ok := v["$ref"].(string); ok && schemas[strings.TrimPrefix(ref, "#/components/schemas/")] == nil {
				t.Errorf("%s points nowhere", ref)
			}
			for _, item := range v {
				walk(item)
			}
		}
	}
	walk(spec)
	for name, schema := range schemas {
		if len(schema.(map[string]any)) == 0 {
			t.Errorf("schema %s is empty", name)
		}
	}
	if bytes.Contains(w.Body.Bytes(), []byte(`"hash"`)) {
		t.Error("the token hash is documented")
	}
}

func TestInactiveRoutesStayOutOfTheDocs(t *testing.T) {
	_, handler := apiTestServer(t, nil)
	for _, path := range []string{"/api/v1/openapi.json", "/api/v1/llms.txt", "/api/v1/api-catalog"} {
		if strings.Contains(ask(t, handler, "GET", path, "", "").Body.String(), "/dev/reset") {
			t.Errorf("%s lists the development reset", path)
		}
	}
}

func TestWrongMethodNamesTheRightOnes(t *testing.T) {
	_, handler := apiTestServer(t, nil)
	w := ask(t, handler, "DELETE", "/api/v1/settings", "", "")
	out := answer(t, w, 405)
	if w.Header().Get("Allow") != "GET, PATCH" || out["code"] != "method_not_allowed" {
		t.Errorf("Allow %q, %v", w.Header().Get("Allow"), out)
	}
	if out := answer(t, ask(t, handler, "GET", "/api/nothing", "", ""), 404); out["code"] != "unknown_api_endpoint" || out["openapi"] != "/api/v1/openapi.json" {
		t.Errorf("%v", out)
	}
}

func TestVersionedPathsKeepEncodedSlashes(t *testing.T) {
	for typed, want := range map[string]string{
		"/api/v1/printer-connections/a%2Fb/credentials": "/api/printer-connections/a%2Fb/credentials",
		"/api/v1/slices/x/gcode":                        "/api/jobs/x/download",
		"/api/v1/slices/x%2Fgcode":                      "/api/jobs/x%2Fgcode",
		"/%61pi/v1/files/missing":                       "/api/blobs/missing",
	} {
		r := httptest.NewRequest("GET", typed, nil)
		canonicalAPIPath(r.URL)
		if got := r.URL.EscapedPath(); got != want {
			t.Errorf("%s became %s, want %s", typed, got, want)
		}
	}
}

func TestScopesOfNewRoutes(t *testing.T) {
	for _, row := range []struct{ method, path, want string }{
		{"GET", "/api/printer-connections/p1/credentials", "admin"},
		{"HEAD", "/api/printer-connections/p1/credentials", "admin"},
		{"GET", "/api/printer-connections/a%2Fb/credentials", "admin"},
		{"GET", "/api/printer-connections/p1/%63redentials", "admin"},
		{"GET", "/api/printer-connections/credentials", "read"},
		{"GET", "/api/printer-connections/p1", "read"},
		{"POST", "/api/printer-connections/p1/gcode", "print"},
		{"GET", "/api/fleet/summary", "read"},
		{"GET", "/api/diagnostics", "read"},
		{"POST", "/api/jobs/j1/wait", "read"},
		{"GET", "/api/jobs/j1/preflight", "read"},
		{"POST", "/api/jobs/j1/send", "print"},
		{"DELETE", "/api/prints/p1", "print"},
		{"PATCH", "/api/library/filaments/f1", "admin"},
		{"GET", "/api/logs", "admin"},
	} {
		if got := routeScope(httptest.NewRequest(row.method, row.path, nil)); got != row.want {
			t.Errorf("%s %s needs %q, want %q", row.method, row.path, got, row.want)
		}
	}
}
