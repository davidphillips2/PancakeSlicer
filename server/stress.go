package main

import (
	"bytes"
	"context"
	"encoding/json"
	"encoding/xml"
	"errors"
	"fmt"
	"io"
	"io/fs"
	"math"
	"net/http"
	"os"
	"os/exec"
	"path/filepath"
	"regexp"
	"strconv"
	"strings"
	"time"
)

const (
	stressFileKey       = "nonplanar_stress_file"
	stressInspectLimit  = 30 * time.Second
	stressConfigEntries = 32 << 20
	stressLoadsKey      = "adaptive_stress_loads"
	stressLoadsBytes    = 512 << 10
	stressLoadRegions   = 64
	stressRegionPoints  = 256
	stressLoadReach     = 1e4
)

var (
	stressReference = regexp.MustCompile(`^(?:sha256:|input/)?([0-9a-f]{64})(?:\.frd)?$`)
	stressSelected  = regexp.MustCompile(`["'>=]\s*stress\s*(?:["'<\r\n]|$)`)
	stressMetadata  = regexp.MustCompile(`<[A-Za-z_][^<>]*["']` + stressFileKey + `["'][^<>]*>`)
	stressAttribute = regexp.MustCompile(`(\svalue\s*=\s*)("[^"]*"|'[^']*')`)
	stressOption    = regexp.MustCompile(`(<option\s[^<>]*["']` + stressFileKey + `["'][^<>]*>)([^<]*)(</option>)`)
	adaptiveOn      = regexp.MustCompile(`adaptive_stress_infill["'\s:=>\[]*(?:value\s*=\s*["'])?(?:1|true)\b`)
	wallsOn         = regexp.MustCompile(`adaptive_stress_walls["'\s:=>\[]*(?:value\s*=\s*["'])?[1-9]`)
	adaptiveFromFrd = regexp.MustCompile(`adaptive_stress_source["'\s:=>\[]*(?:value\s*=\s*["'])?file\b`)
	stressLine      = regexp.MustCompile(`(?m)^([;\s]*` + stressFileKey + `[ \t]*=)([^\r\n]*)`)
)

var (
	errStressReference = errors.New("stress file is not an uploaded blob")
	errStressMissing   = errors.New("stress file is not on the server")
)

type stressQuery struct {
	SHA256       string  `json:"sha256" doc:"A CalculiX .frd file sent to /files"`
	Threshold    float64 `json:"threshold,omitempty" doc:"0.05 to 0.95, default 0.3. Weaker stress is left out"`
	TensionRatio float64 `json:"tension_ratio,omitempty" doc:"0 to 5, default 0.5. Tension counts where it reaches this share of the compression"`
}

func (s *Server) inspectStress(w http.ResponseWriter, r *http.Request) {
	req := stressQuery{Threshold: 0.3, TensionRatio: 0.5}
	if json.NewDecoder(http.MaxBytesReader(w, r.Body, 4<<10)).Decode(&req) != nil {
		fail(w, 400, "stress_inspect_invalid")
		return
	}
	if !blobDigest.MatchString(req.SHA256) {
		fail(w, 400, "digests_must_lowercase_hex")
		return
	}
	if !(req.Threshold >= 0.05 && req.Threshold <= 0.95) {
		fail(w, 400, "must_v_v", "threshold", 0.05, 0.95)
		return
	}
	if !(req.TensionRatio >= 0 && req.TensionRatio <= 5) {
		fail(w, 400, "must_v_v", "tension_ratio", 0, 5)
		return
	}
	if !s.blobs.has(req.SHA256) && !s.blobs.adopt(req.SHA256) {
		writeJSON(w, 409, map[string]any{"error": newFailure("stress_file_missing").Error, "code": "blob_missing", "missing": []string{req.SHA256}})
		return
	}
	ctx, cancel := context.WithTimeout(r.Context(), stressInspectLimit)
	defer cancel()
	select {
	case surfaceSlots <- struct{}{}:
		defer func() { <-surfaceSlots }()
	case <-ctx.Done():
		fail(w, 504, "stress_inspect_timeout")
		return
	}
	dir, err := os.MkdirTemp(s.cfg.JobRoot, "stress-")
	if err != nil {
		fail(w, storageStatus(err), "file_storage_server_isnt")
		return
	}
	defer os.RemoveAll(dir)
	number := func(v float64) string { return strconv.FormatFloat(v, 'f', -1, 64) }
	cmd := exec.CommandContext(ctx, s.cfg.Tool, "--inspect-frd", s.blobs.path(req.SHA256),
		"--stress-threshold", number(req.Threshold), "--stress-tension-ratio", number(req.TensionRatio))
	cmd.Dir, cmd.Env = dir, engineEnv(dir)
	if err := s.cfg.limitJobMemory(cmd); err != nil {
		fail(w, 500, "http_internal", err.Error())
		return
	}
	configureJobProcess(cmd)
	cmd.WaitDelay = 5 * time.Second
	var stdout, stderr bytes.Buffer
	cmd.Stdout, cmd.Stderr = &stdout, &stderr
	err = cmd.Run()
	if ctx.Err() != nil {
		fail(w, 504, "stress_inspect_timeout")
		return
	}
	var exit *exec.ExitError
	if err != nil && !errors.As(err, &exit) {
		fail(w, 500, "http_internal", sanitizeToolError(err))
		return
	}
	if err != nil || !json.Valid(stdout.Bytes()) {
		var lines lastLines
		scanLines(&stderr, lines.add)
		if err == nil {
			err = errors.New("returned no stress data")
		}
		fail(w, 400, "stress_file_unreadable", lines.message(err))
		return
	}
	w.Header().Set("Content-Type", "application/json")
	w.Write(stdout.Bytes())
}

type stressRegion struct {
	Points [][3]float64 `json:"points"`
	Radius float64      `json:"radius"`
	Force  *[3]float64  `json:"force,omitempty"`
}

type stressLoads struct {
	Anchors []stressRegion `json:"anchors"`
	Loads   []stressRegion `json:"loads"`
}

type stressLoadsError struct{ reason string }

func (e *stressLoadsError) Error() string { return e.reason }

var (
	configEscapes   = strings.NewReplacer(`\`, `\\`, `"`, `\"`)
	configUnescapes = strings.NewReplacer(`\\`, `\`, `\"`, `"`, `\n`, "\n", `\r`, "\r")
)

func (r stressRegion) check(load bool) error {
	near := func(values ...float64) bool {
		for _, v := range values {
			if math.IsNaN(v) || math.Abs(v) > stressLoadReach {
				return false
			}
		}
		return true
	}
	switch {
	case len(r.Points) == 0 || len(r.Points) > stressRegionPoints:
		return &stressLoadsError{fmt.Sprintf("a region takes 1 to %d points", stressRegionPoints)}
	case !(r.Radius > 0) || !near(r.Radius):
		return &stressLoadsError{"radius must be above 0 mm"}
	case load && (r.Force == nil || !near(r.Force[:]...) || *r.Force == [3]float64{}):
		return &stressLoadsError{"a load needs a force [x, y, z] in newtons"}
	}
	for _, p := range r.Points {
		if !near(p[:]...) {
			return &stressLoadsError{"a point is too far from the part"}
		}
	}
	return nil
}

func canonicalLoads(value string) (string, error) {
	text := strings.TrimSpace(value)
	if text == "" {
		return "", nil
	}
	if len(text) > stressLoadsBytes {
		return "", &stressLoadsError{"too many points"}
	}
	if strings.Contains(text, `\"`) {
		text = configUnescapes.Replace(text)
	}
	loads := stressLoads{Anchors: []stressRegion{}, Loads: []stressRegion{}}
	if err := json.Unmarshal([]byte(text), &loads); err != nil {
		return "", &stressLoadsError{`expected {"anchors": [...], "loads": [...]}`}
	}
	if len(loads.Anchors)+len(loads.Loads) > stressLoadRegions {
		return "", &stressLoadsError{fmt.Sprintf("at most %d regions", stressLoadRegions)}
	}
	for i := range loads.Anchors {
		loads.Anchors[i].Force = nil
		if err := loads.Anchors[i].check(false); err != nil {
			return "", err
		}
	}
	for _, region := range loads.Loads {
		if err := region.check(true); err != nil {
			return "", err
		}
	}
	if len(loads.Anchors)+len(loads.Loads) == 0 {
		return "", nil
	}
	raw, err := json.Marshal(loads)
	return configEscapes.Replace(string(raw)), err
}

type stressStage struct {
	blobs    *blobStore
	dir      string
	export   bool
	used     bool
	adaptive bool
	fromFrd  bool
}

func (t *stressStage) look(data []byte) {
	t.used = t.used || stressSelected.Match(data)
	t.adaptive = t.adaptive || adaptiveOn.Match(data) || wallsOn.Match(data)
	t.fromFrd = t.fromFrd || adaptiveFromFrd.Match(data)
}

func (t *stressStage) lookAt(key, value string) {
	t.used = t.used || key == "nonplanar_mode" && value == "stress"
	t.adaptive = t.adaptive || key == "adaptive_stress_infill" && (value == "1" || value == "true") || key == "adaptive_stress_walls" && value != "" && value != "0"
	t.fromFrd = t.fromFrd || key == "adaptive_stress_source" && value == "file"
}

func (t *stressStage) resolve(value string) (string, error) {
	value = strings.TrimSpace(value)
	if value == "" {
		return "", nil
	}
	found := stressReference.FindStringSubmatch(value)
	if found == nil {
		return "", errStressReference
	}
	sum := found[1]
	if t.export {
		return "sha256:" + sum, nil
	}
	if !t.used {
		return "", nil
	}
	name := sum + ".frd"
	path := filepath.Join(t.dir, name)
	if _, err := os.Stat(path); err == nil {
		return "input/" + name, nil
	}
	if !t.blobs.has(sum) && !t.blobs.adopt(sum) {
		return "", errStressMissing
	}
	if err := t.blobs.stage(sum, path, false); errors.Is(err, fs.ErrNotExist) {
		return "", errStressMissing
	} else if err != nil {
		return "", err
	}
	return "input/" + name, nil
}

func (t *stressStage) resolveSaved(value string) (string, error) {
	resolved, err := t.resolve(value)
	if errors.Is(err, errStressReference) && !t.used {
		return "", nil
	}
	return resolved, err
}

func walkStress(node any, resolve func(string) (string, error)) (bool, error) {
	changed := false
	switch v := node.(type) {
	case []any:
		for _, child := range v {
			did, err := walkStress(child, resolve)
			if err != nil {
				return false, err
			}
			changed = changed || did
		}
	case map[string]any:
		for key, child := range v {
			if key == stressLoadsKey {
				text, ok := child.(string)
				if !ok {
					raw, err := json.Marshal(child)
					if err != nil {
						return false, err
					}
					text = string(raw)
				}
				loads, err := canonicalLoads(text)
				if err != nil {
					return false, err
				}
				if !ok || loads != text {
					v[key], changed = loads, true
				}
				continue
			}
			if key != stressFileKey {
				did, err := walkStress(child, resolve)
				if err != nil {
					return false, err
				}
				changed = changed || did
				continue
			}
			text, ok := child.(string)
			if !ok {
				return false, errStressReference
			}
			resolved, err := resolve(text)
			if err != nil {
				return false, err
			}
			if resolved != text {
				v[key], changed = resolved, true
			}
		}
	}
	return changed, nil
}

func rewriteStressJSON(data []byte, resolve func(string) (string, error)) ([]byte, error) {
	decoder := json.NewDecoder(bytes.NewReader(data))
	decoder.UseNumber()
	var node any
	if err := decoder.Decode(&node); err != nil {
		if bytes.Contains(data, []byte("stress_file")) || bytes.Contains(data, []byte(`\u`)) {
			return nil, errStressReference
		}
		return data, nil
	}
	changed, err := walkStress(node, resolve)
	if err != nil || !changed {
		return data, err
	}
	var out bytes.Buffer
	encoder := json.NewEncoder(&out)
	encoder.SetEscapeHTML(false)
	if err := encoder.Encode(node); err != nil {
		return nil, err
	}
	return out.Bytes(), nil
}

func (t *stressStage) rewriteProjectConfig(data []byte) ([]byte, error) {
	text := bytes.TrimSpace(bytes.TrimPrefix(data, []byte("\xef\xbb\xbf")))
	if len(text) == 0 {
		return data, nil
	}
	if text[0] == '{' || text[0] == '[' {
		return rewriteStressJSON(text, t.resolveSaved)
	}
	var failed error
	swap := func(value string) string {
		resolved, err := t.resolveSaved(value)
		if err != nil && failed == nil {
			failed = err
		}
		return resolved
	}
	if text[0] != '<' {
		out := stressLine.ReplaceAllFunc(data, func(line []byte) []byte {
			part := stressLine.FindSubmatch(line)
			return append(append([]byte{}, part[1]...), " "+swap(string(part[2]))...)
		})
		return out, failed
	}
	out := stressMetadata.ReplaceAllFunc(data, func(tag []byte) []byte {
		return stressAttribute.ReplaceAllFunc(tag, func(attribute []byte) []byte {
			part := stressAttribute.FindSubmatch(attribute)
			return []byte(string(part[1]) + `"` + swap(string(part[2][1:len(part[2])-1])) + `"`)
		})
	})
	out = stressOption.ReplaceAllFunc(out, func(tag []byte) []byte {
		part := stressOption.FindSubmatch(tag)
		return []byte(string(part[1]) + swap(string(part[2])) + string(part[3]))
	})
	if failed != nil {
		return nil, failed
	}
	return out, t.checkMarkup(out)
}

func (t *stressStage) checkMarkup(data []byte) error {
	check := func(value string) error {
		resolved, err := t.resolve(value)
		if err != nil {
			return err
		}
		if resolved != strings.TrimSpace(value) {
			return errStressReference
		}
		return nil
	}
	decoder := xml.NewDecoder(bytes.NewReader(data))
	inside := false
	for {
		token, err := decoder.Token()
		if err == io.EOF {
			return nil
		}
		if err != nil {
			if bytes.Contains(data, []byte("stress_file")) || bytes.Contains(data, []byte("&#")) {
				return errStressReference
			}
			return nil
		}
		switch e := token.(type) {
		case xml.StartElement:
			inside = false
			value := ""
			for _, attribute := range e.Attr {
				if attribute.Value == stressFileKey {
					inside = true
				}
				if attribute.Name.Local == "value" {
					value = attribute.Value
				}
			}
			if inside {
				if err := check(value); err != nil {
					return err
				}
			}
		case xml.CharData:
			if inside {
				if err := check(string(e)); err != nil {
					return err
				}
			}
		case xml.EndElement:
			inside = false
		}
	}
}

func projectConfigEntry(name string) bool {
	name = strings.ToLower(name)
	return strings.HasPrefix(name, "metadata/") && (strings.HasSuffix(name, ".config") || strings.HasSuffix(name, ".xml"))
}

func readProjectConfigs(ctx context.Context, path string) (map[string][]byte, error) {
	archive, err := openProject(ctx, path)
	if err != nil {
		return nil, err
	}
	defer archive.Close()
	out := map[string][]byte{}
	for _, entry := range archive.File {
		if !projectConfigEntry(entry.Name) {
			continue
		}
		stream, err := entry.Open()
		if err != nil {
			return nil, err
		}
		data, err := io.ReadAll(io.LimitReader(&projectReader{archive: archive, src: stream}, stressConfigEntries+1))
		stream.Close()
		if err != nil {
			return nil, err
		}
		if len(data) > stressConfigEntries {
			return nil, projectTooLarge(entry.Name + " is over 32 MiB — too large to read.")
		}
		out[entry.Name] = data
	}
	return out, nil
}

func (s *Server) stageStressFiles(ctx context.Context, j *Job, req *JobRequest, presets *jobPresets) error {
	t := &stressStage{blobs: s.blobs, dir: filepath.Join(j.Dir, "input"), export: req.Output == "3mf", adaptive: req.Output == "stress-preview" || req.Output == "strength-orient"}
	if presets != nil && presets.process != nil {
		for _, key := range []string{"adaptive_stress_infill", "adaptive_stress_walls", "adaptive_stress_source"} {
			t.lookAt(key, stringValue(presets.process.Config[key]))
		}
	}
	for _, pairs := range [][][2]string{req.Overrides, req.ProjectSettings} {
		for _, pair := range pairs {
			t.lookAt(pair[0], pair[1])
		}
	}
	documents := map[string][]byte{}
	for _, name := range []string{"plate.json", "edits.json"} {
		data, err := os.ReadFile(filepath.Join(t.dir, name))
		if errors.Is(err, fs.ErrNotExist) {
			continue
		}
		if err != nil {
			return err
		}
		documents[name] = data
		t.look(data)
	}
	projects := map[string]map[string][]byte{}
	for _, name := range req.Files {
		if !strings.EqualFold(filepath.Ext(name), ".3mf") {
			continue
		}
		configs, err := readProjectConfigs(ctx, filepath.Join(t.dir, name))
		if err != nil {
			return err
		}
		projects[name] = configs
		for _, data := range configs {
			t.look(data)
		}
	}
	t.used = t.used || t.adaptive && t.fromFrd
	for _, pairs := range []*[][2]string{&req.Overrides, &req.ProjectSettings} {
		next := append([][2]string(nil), *pairs...)
		for i, pair := range next {
			resolve := t.resolve
			switch pair[0] {
			case stressFileKey:
			case stressLoadsKey:
				resolve = canonicalLoads
			default:
				continue
			}
			resolved, err := resolve(pair[1])
			if err != nil {
				return err
			}
			next[i][1] = resolved
		}
		*pairs = next
	}
	for name, data := range documents {
		next, err := rewriteStressJSON(data, t.resolve)
		if err != nil {
			return err
		}
		if !bytes.Equal(next, data) {
			if err := os.WriteFile(filepath.Join(t.dir, name), next, 0600); err != nil {
				return err
			}
		}
	}
	for name, configs := range projects {
		dirty := false
		for _, data := range configs {
			next, err := t.rewriteProjectConfig(data)
			if err != nil {
				return err
			}
			dirty = dirty || !bytes.Equal(next, data)
		}
		if dirty {
			if _, err := rewriteProject(filepath.Join(t.dir, name), projectConfigEntry, t.rewriteProjectConfig); err != nil {
				return fmt.Errorf("rewrite %s: %w", name, err)
			}
		}
	}
	return nil
}

func stressFailure(w http.ResponseWriter, err error) {
	var loads *stressLoadsError
	switch {
	case errors.As(err, &loads):
		fail(w, 400, "stress_loads_invalid", loads.reason)
	case errors.Is(err, errStressReference):
		fail(w, 400, "stress_file_reference")
	case errors.Is(err, errStressMissing):
		fail(w, 409, "stress_file_missing")
	case storageFull(err):
		fail(w, 507, "server_couldnt_save_uploaded")
	default:
		fail(w, projectFailureStatus(err), "http_invalid", err.Error())
	}
}
