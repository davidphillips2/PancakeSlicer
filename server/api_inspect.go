package main

import (
	"bufio"
	"encoding/json"
	"errors"
	"fmt"
	"math"
	"net/http"
	"net/url"
	"regexp"
	"slices"
	"sort"
	"strconv"
	"strings"
	"sync"
)

type inspectFilament struct {
	Filament int     `json:"filament" doc:"1-based"`
	Type     string  `json:"type,omitempty"`
	Color    string  `json:"color,omitempty"`
	Preset   string  `json:"preset,omitempty"`
	G        float64 `json:"g"`
	MM       float64 `json:"mm"`
	Cost     float64 `json:"cost,omitempty"`
}

type inspectFeature struct {
	Feature  string  `json:"feature"`
	TimeS    float64 `json:"time_s"`
	TimePct  float64 `json:"time_pct"`
	LengthMM float64 `json:"length_mm"`
	Volume   float64 `json:"volume_mm3"`
	MaxSpeed float64 `json:"max_speed_mm_s"`
	AvgSpeed float64 `json:"avg_speed_mm_s"`
	MinWidth float64 `json:"min_width_mm"`
	MaxWidth float64 `json:"max_width_mm"`
	MaxFlow  float64 `json:"max_flow_mm3_s"`
}

type inspectTravel struct {
	TimeS       float64 `json:"time_s"`
	LengthMM    float64 `json:"length_mm"`
	Retractions int     `json:"retractions"`
}

type inspectBed struct {
	Fits   bool       `json:"fits"`
	Min    [2]float64 `json:"min"`
	Max    [2]float64 `json:"max"`
	Height float64    `json:"height_mm,omitempty"`
	Margin float64    `json:"smallest_margin_mm" doc:"Distance from the print to the nearest bed edge, negative when it sticks out"`
}

type inspectSupport struct {
	Enabled bool    `json:"enabled"`
	Used    bool    `json:"used"`
	TimeS   float64 `json:"time_s"`
	Volume  float64 `json:"volume_mm3"`
}

type inspectWalls struct {
	Nozzle   float64 `json:"nozzle_mm,omitempty"`
	Thinnest float64 `json:"narrowest_line_mm"`
	NarrowMM float64 `json:"narrow_length_mm" doc:"Wall length printed narrower than 80% of the nozzle"`
	LengthMM float64 `json:"length_mm" doc:"All wall length"`
}

type inspectCheck struct {
	ID      string `json:"id" doc:"bed_fit, islands, overhangs, bridges, adhesion, thin_walls or clearance"`
	Status  string `json:"status" doc:"pass or warn"`
	Message string `json:"message"`
	Layer   int    `json:"layer,omitempty"`
}

type gcodeHit struct {
	Line    int      `json:"line"`
	Layer   int      `json:"layer"`
	Z       float64  `json:"z_mm"`
	Feature string   `json:"feature,omitempty"`
	Text    string   `json:"text"`
	Before  []string `json:"before,omitempty"`
	After   []string `json:"after,omitempty"`
}

type gcodeExcerpt struct {
	TotalLines   int        `json:"total_lines"`
	TotalLayers  int        `json:"total_layers"`
	Search       string     `json:"search,omitempty"`
	Matches      []gcodeHit `json:"matches,omitempty"`
	TotalMatches int        `json:"total_matches"`
	Layer        int        `json:"layer,omitempty"`
	Z            float64    `json:"z_mm,omitempty"`
	FirstLine    int        `json:"first_line,omitempty"`
	LastLine     int        `json:"last_line,omitempty"`
	Lines        []string   `json:"lines,omitempty"`
	NextOffset   int        `json:"next_offset,omitempty" doc:"Pass as offset to read on"`
}

type featureTotals struct {
	time, length, volume, minWidth, maxWidth, maxSpeed, maxFlow float64
}

func featureName(role uint8) string {
	if int(role) >= len(roleNames) {
		return "other"
	}
	return strings.ReplaceAll(strings.ToLower(roleNames[role]), " ", "_")
}

func (a *analysis) scanFeatures(st *moveStream) {
	a.features = map[uint8]*featureTotals{}
	a.thinnest = math.Inf(1)
	a.wallWidths = map[int]float64{}
	for i := 1; i < len(st.moves); i++ {
		m, p := st.moves[i], st.moves[i-1]
		length := math.Sqrt(float64((m.x-p.x)*(m.x-p.x) + (m.y-p.y)*(m.y-p.y) + (m.z-p.z)*(m.z-p.z)))
		if m.typ == mvTravel {
			a.travel.time += float64(m.time)
			a.travel.length += length
			continue
		}
		if m.typ != mvExtrude || m.role == roleNone {
			continue
		}
		f := a.features[m.role]
		if f == nil {
			f = &featureTotals{minWidth: math.Inf(1)}
			a.features[m.role] = f
		}
		width := float64(m.width)
		f.time += float64(m.time)
		f.length += length
		f.volume += float64(m.mm3) * length
		f.maxSpeed = max(f.maxSpeed, float64(m.feed))
		f.maxFlow = max(f.maxFlow, float64(m.mm3)*float64(m.feed))
		if width > 0 && length > 0.5 {
			f.minWidth, f.maxWidth = min(f.minWidth, width), max(f.maxWidth, width)
			if m.role >= 1 && m.role <= 3 {
				a.thinnest = min(a.thinnest, width)
				a.wallWidths[int(width*100)] += length
			}
		}
	}
}

func (a *analysis) featureList(total float64) []inspectFeature {
	out := []inspectFeature{}
	for role, f := range a.features {
		row := inspectFeature{Feature: featureName(role), TimeS: r2(f.time), LengthMM: r2(f.length), Volume: r2(f.volume), MaxSpeed: r2(f.maxSpeed), MinWidth: r2(f.minWidth), MaxWidth: r2(f.maxWidth), MaxFlow: r2(f.maxFlow)}
		if total > 0 {
			row.TimePct = math.Round(1000*f.time/total) / 10
		}
		if f.time > 0 {
			row.AvgSpeed = r2(f.length / f.time)
		}
		out = append(out, row)
	}
	sort.Slice(out, func(i, j int) bool { return out[i].TimeS > out[j].TimeS })
	return out
}

var inspectSettings = []string{"printer_settings_id", "print_settings_id", "filament_settings_id", "nozzle_diameter", "layer_height", "initial_layer_print_height", "wall_loops", "top_shell_layers", "bottom_shell_layers",
	"sparse_infill_density", "sparse_infill_pattern", "enable_support", "support_type", "support_threshold_angle", "brim_type", "brim_width", "raft_layers", "seam_position", "spiral_mode", "ironing_type",
	"outer_wall_speed", "inner_wall_speed", "sparse_infill_speed", "travel_speed", "default_acceleration", "curr_bed_type", "print_sequence", "nonplanar_mode"}

func bedCorners(area string) (low, high [2]float64, ok bool) {
	points := splitConfig(area)
	b := newBox()
	for _, point := range points {
		x, y, cut := strings.Cut(point, "x")
		fx, ex := strconv.ParseFloat(x, 64)
		fy, ey := strconv.ParseFloat(y, 64)
		if !cut || ex != nil || ey != nil {
			return low, high, false
		}
		b.add(fx, fy, 0)
	}
	return [2]float64{r2(b.x0), r2(b.y0)}, [2]float64{r2(b.x1), r2(b.y1)}, len(points) > 2
}

func bedFit(b *bounds, config map[string]string) *inspectBed {
	low, high, ok := bedCorners(config["printable_area"])
	if b == nil || !ok {
		return nil
	}
	out := &inspectBed{Min: low, Max: high}
	out.Margin = r2(min(b.Min[0]-low[0], b.Min[1]-low[1], high[0]-b.Max[0], high[1]-b.Max[1]))
	out.Fits = out.Margin >= -0.01
	if height := configNumber(config, "printable_height", 0); height != nil {
		out.Height = *height
		out.Fits = out.Fits && b.Max[2] <= *height+0.01
	}
	return out
}

func (out *SliceInspect) deepen(j *Job, a *analysis, config map[string]string) {
	var rec struct {
		Statistics struct {
			Cost      *float64 `json:"total_cost"`
			Extruders []struct {
				ID int     `json:"extruder_id"`
				G  float64 `json:"used_filament_g"`
				MM float64 `json:"used_filament_mm"`
			} `json:"per_extruder"`
		} `json:"statistics"`
		Totals struct {
			Retractions int `json:"retractions"`
		} `json:"totals"`
	}
	_ = json.Unmarshal(j.Record(), &rec)
	at := func(key string, i int) string {
		if list := splitConfig(config[key]); i < len(list) {
			return list[i]
		}
		return ""
	}
	out.Filaments = []inspectFilament{}
	for _, e := range rec.Statistics.Extruders {
		row := inspectFilament{Filament: e.ID + 1, Type: at("filament_type", e.ID), Color: at("filament_colour", e.ID), Preset: at("filament_settings_id", e.ID), G: r2(e.G), MM: r2(e.MM)}
		if price, err := strconv.ParseFloat(at("filament_cost", e.ID), 64); err == nil {
			row.Cost = r2(e.G * price / 1000)
		}
		out.Filaments = append(out.Filaments, row)
	}
	if rec.Statistics.Cost != nil {
		out.Summary.Cost = rnd(*rec.Statistics.Cost)
	}
	out.Features = a.featureList(out.Summary.TimeS)
	out.Travel = inspectTravel{r2(a.travel.time), r2(a.travel.length), rec.Totals.Retractions}
	for role, f := range a.features {
		if isSupport(role) {
			out.Support.Used = true
			out.Support.TimeS += f.time
			out.Support.Volume += f.volume
		}
	}
	out.Support.Enabled = config["enable_support"] == "1"
	out.Support.TimeS, out.Support.Volume = r2(out.Support.TimeS), r2(out.Support.Volume)
	if nozzle := configNumber(config, "nozzle_diameter", 0); nozzle != nil {
		out.Walls.Nozzle = *nozzle
		for width, length := range a.wallWidths {
			out.Walls.LengthMM += length
			if float64(width)/100 < *nozzle*0.8-0.005 {
				out.Walls.NarrowMM += length
			}
		}
		out.Walls.NarrowMM, out.Walls.LengthMM = r2(out.Walls.NarrowMM), r2(out.Walls.LengthMM)
	}
	out.Walls.Thinnest = r2(a.thinnest)
	out.Bed = bedFit(out.Summary.BBoxBrim, config)
	out.Settings = map[string]string{}
	for _, key := range inspectSettings {
		if value, ok := config[key]; ok {
			out.Settings[key] = logPrefix(value, 200)
		}
	}
	out.Checks = out.check(a)
}

func (out *SliceInspect) check(a *analysis) []inspectCheck {
	list := []inspectCheck{}
	add := func(id string, bad bool, layer int, good, message string, args ...any) {
		if bad {
			list = append(list, inspectCheck{id, "warn", fmt.Sprintf(message, args...), layer})
		} else {
			list = append(list, inspectCheck{ID: id, Status: "pass", Message: good})
		}
	}
	if out.Bed != nil {
		add("bed_fit", !out.Bed.Fits, 0, "The print fits the bed.", "The print sticks out of the printable area by %g mm or is taller than %g mm.", math.Max(0, -out.Bed.Margin), out.Bed.Height)
	}
	worst := map[string]hotspot{}
	counts := map[string]int{}
	for _, h := range a.hotspots {
		if h.Severity == "low" || h.Kind == "long_bridge" && h.Severity != "high" {
			continue
		}
		counts[h.Kind]++
		if h.Area > worst[h.Kind].Area {
			worst[h.Kind] = h
		}
	}
	supports := "Supports are off."
	if out.Support.Used {
		supports = "Supports are on, but don't reach it."
	}
	island, overhang, bridge := worst["floating_island"], worst["unsupported_overhang"], worst["long_bridge"]
	add("islands", counts["floating_island"] > 0, island.Layer, "Nothing starts in mid-air.", "%d areas start in mid-air, the largest %g mm² at layer %d. %s", counts["floating_island"], island.Area, island.Layer, supports)
	add("overhangs", counts["unsupported_overhang"] > 0, overhang.Layer, "No large unsupported overhangs.", "%g mm² of steep overhang has nothing under it near layer %d. %s", overhang.Area, overhang.Layer, supports)
	add("bridges", counts["long_bridge"] > 0, bridge.Layer, "No long bridges.", "A bridge spans %g mm at layer %d.", bridge.Span, bridge.Layer)
	add("adhesion", out.Adhesion.Ratio > 6 && out.Adhesion.Brim < 50 || out.Adhesion.Contact < 30, 1, "The first layer has enough contact.",
		"The first layer covers %g mm² and the print is %g times taller than it is wide. Consider a brim.", out.Adhesion.Contact, out.Adhesion.Ratio)
	add("thin_walls", out.Walls.NarrowMM > out.Walls.LengthMM/100, 0, "Hardly any wall is thinner than the nozzle.", "%g mm of wall is printed narrower than 80%% of the %g mm nozzle, down to %g mm.", out.Walls.NarrowMM, out.Walls.Nozzle, out.Walls.Thinnest)
	add("clearance", out.Nonplanar.Hits > 0, 0, "The head stays clear of the print.", "The nozzle or head touches the print in %d moves.", out.Nonplanar.Hits)
	return list
}

type excerptRequest struct {
	search                       string
	match                        func(string) bool
	layer, line, context, offset int
	limit                        int
}

func excerptOf(r *http.Request) (*excerptRequest, error) {
	q, err := url.ParseQuery(r.URL.RawQuery)
	if err != nil {
		return nil, errors.New("the query can't be read, so encode ; as %3B")
	}
	number := func(key string, standard, most int) int {
		n, err := strconv.Atoi(q.Get(key))
		if err != nil {
			return standard
		}
		return max(0, min(n, most))
	}
	e := &excerptRequest{search: q.Get("search"), layer: number("layer", 0, math.MaxInt32), line: number("line", 0, math.MaxInt32), context: number("context", 0, 10), offset: number("offset", 0, math.MaxInt32), limit: max(1, number("limit", 50, 1000))}
	if e.search == "" && e.layer == 0 && e.line == 0 {
		return nil, nil
	}
	low := strings.ToLower(e.search)
	e.match = func(line string) bool { return strings.Contains(strings.ToLower(line), low) }
	if on := q.Get("regex"); on == "1" || on == "true" {
		re, err := regexp.Compile("(?i)" + e.search)
		if err != nil {
			return nil, err
		}
		e.match = re.MatchString
	}
	return e, nil
}

func (e *excerptRequest) read(path string) (*gcodeExcerpt, error) {
	f, err := openStored(path)
	if err != nil {
		return nil, err
	}
	defer f.Close()
	out := &gcodeExcerpt{Search: e.search, Layer: e.layer}
	sc := bufio.NewScanner(f)
	sc.Buffer(make([]byte, 64<<10), 16<<20)
	layer, z, feature := 0, 0.0, ""
	before := []string{}
	for sc.Scan() {
		line := strings.TrimSuffix(sc.Text(), "\r")
		out.TotalLines++
		if strings.HasPrefix(line, ";") {
			switch tag := strings.TrimSpace(line[1:]); {
			case tag == "LAYER_CHANGE" || tag == "CHANGE_LAYER":
				layer++
			case strings.HasPrefix(tag, "Z:"):
				z, _ = strconv.ParseFloat(strings.TrimSpace(tag[2:]), 64)
			case strings.HasPrefix(tag, "Z_HEIGHT:"):
				z, _ = strconv.ParseFloat(strings.TrimSpace(tag[9:]), 64)
			case strings.HasPrefix(tag, "TYPE:"):
				feature = tag[5:]
			case strings.HasPrefix(tag, "FEATURE:"):
				feature = strings.TrimSpace(tag[8:])
			}
		}
		for i := len(out.Matches) - 1; i >= 0 && e.context > 0; i-- {
			if m := &out.Matches[i]; len(m.After) < e.context && out.TotalLines <= m.Line+e.context {
				m.After = append(m.After, logPrefix(line, 400))
			} else {
				break
			}
		}
		inside := (e.layer == 0 || layer == e.layer) && out.TotalLines >= e.line
		if inside && e.search != "" && e.match(line) {
			if out.TotalMatches >= e.offset && len(out.Matches) < e.limit {
				out.Matches = append(out.Matches, gcodeHit{Line: out.TotalLines, Layer: layer, Z: z, Feature: feature, Text: logPrefix(line, 400), Before: slices.Clone(before)})
			}
			out.TotalMatches++
		}
		if inside && e.search == "" {
			if out.FirstLine == 0 {
				out.FirstLine = out.TotalLines
			}
			out.LastLine = out.TotalLines
			if at := out.TotalLines - out.FirstLine; at >= e.offset && len(out.Lines) < e.limit {
				out.Lines = append(out.Lines, logPrefix(line, 400))
			}
		}
		if e.layer > 0 && layer == e.layer {
			out.Z = z
		}
		if e.context > 0 {
			if before = append(before, logPrefix(line, 400)); len(before) > e.context {
				before = before[1:]
			}
		}
	}
	out.TotalLayers = layer
	if e.search != "" && out.TotalMatches > e.offset+len(out.Matches) {
		out.NextOffset = e.offset + len(out.Matches)
	}
	if e.search == "" && out.FirstLine > 0 && out.LastLine-out.FirstLine+1 > e.offset+len(out.Lines) {
		out.NextOffset = e.offset + len(out.Lines)
	}
	return out, sc.Err()
}

var excerptSem = make(chan struct{}, 2)

func (s *Server) inspectSlice(w http.ResponseWriter, r *http.Request) {
	j := s.job(w, r)
	if j == nil {
		return
	}
	excerpt, err := excerptOf(r)
	if err != nil {
		fail(w, 400, "search_invalid", err.Error())
		return
	}
	if excerpt == nil && strings.Contains(r.URL.Query().Get("fields"), "gcode") {
		fail(w, 400, "gcode_excerpt_target")
		return
	}
	fields := strings.FieldsFunc(r.URL.Query().Get("fields"), func(c rune) bool { return c == ',' })
	wanted := func(name string) bool { return len(fields) == 0 || slices.Contains(fields, name) }
	out := SliceInspect{}
	if len(fields) != 1 || fields[0] != "gcode" {
		report, err := s.inspectJob(j)
		if err != nil {
			failInspect(w, err)
			return
		}
		out = *report
	}
	if excerpt != nil && wanted("gcode") {
		if j.Request.Output != "gcode" && j.Request.Output != "gcode.3mf" || j.AwaitFinished(r.Context()) != StateDone {
			fail(w, 409, "no_finished_g_code")
			return
		}
		select {
		case excerptSem <- struct{}{}:
			defer func() { <-excerptSem }()
		case <-r.Context().Done():
			return
		}
		if out.Gcode, err = excerpt.read(j.OutputPath("gcode")); err != nil {
			fail(w, 410, "sliced_file_has_expired")
			return
		}
		if excerpt.layer > out.Gcode.TotalLayers {
			fail(w, 400, "layer_out_of_range", out.Gcode.TotalLayers)
			return
		}
	}
	if len(fields) == 0 {
		writeJSON(w, 200, out)
		return
	}
	raw, _ := json.Marshal(out)
	all, some := map[string]json.RawMessage{}, map[string]json.RawMessage{}
	_ = json.Unmarshal(raw, &all)
	for _, name := range fields {
		if value, ok := all[name]; ok {
			some[name] = value
		}
	}
	writeJSON(w, 200, some)
}

type settingDiff struct {
	Key   string `json:"key"`
	Label string `json:"label,omitempty"`
	A     string `json:"a"`
	B     string `json:"b"`
}

type listDiff struct {
	OnlyA []string `json:"only_a"`
	OnlyB []string `json:"only_b"`
	Both  []string `json:"both"`
}

type SliceCompare struct {
	A             string           `json:"a"`
	B             string           `json:"b"`
	Summary       string           `json:"summary"`
	Deltas        map[string]delta `json:"deltas"`
	Features      map[string]delta `json:"feature_time_s" doc:"Seconds per feature"`
	Settings      []settingDiff    `json:"settings" doc:"Settings that differ in the two files, at most 200"`
	SettingsTotal int              `json:"settings_total"`
	Warnings      listDiff         `json:"warnings"`
	Checks        listDiff         `json:"failed_checks"`
}

const maxSettingDiffs = 200

var optionLabels = struct {
	sync.Mutex
	from   *cachedResponse
	labels map[string]string
}{}

func (s *Server) optionLabels() map[string]string {
	if s.cfg.Options == nil {
		return nil
	}
	optionLabels.Lock()
	defer optionLabels.Unlock()
	if optionLabels.from != s.cfg.Options {
		var defs map[string]struct {
			Label string `json:"label"`
			Full  string `json:"full_label"`
		}
		_ = json.Unmarshal(s.cfg.Options.plain, &defs)
		optionLabels.from, optionLabels.labels = s.cfg.Options, map[string]string{}
		for key, def := range defs {
			optionLabels.labels[key] = cmpOr(def.Full, def.Label)
		}
	}
	return optionLabels.labels
}

func (s *Server) settingDiffs(a, b map[string]string) []settingDiff {
	labels, out := s.optionLabels(), []settingDiff{}
	keys := map[string]bool{}
	for _, side := range []map[string]string{a, b} {
		for key := range side {
			_, known := labels[key]
			keys[key] = known || labels == nil
		}
	}
	for _, key := range sortedKeys(keys) {
		if keys[key] && a[key] != b[key] {
			out = append(out, settingDiff{key, labels[key], logPrefix(a[key], 200), logPrefix(b[key], 200)})
		}
	}
	return out
}

func diffLists(a, b []string) listDiff {
	out := listDiff{[]string{}, []string{}, []string{}}
	for _, item := range a {
		if slices.Contains(b, item) {
			out.Both = append(out.Both, item)
		} else {
			out.OnlyA = append(out.OnlyA, item)
		}
	}
	for _, item := range b {
		if !slices.Contains(a, item) {
			out.OnlyB = append(out.OnlyB, item)
		}
	}
	return out
}

func (out *SliceInspect) failed() []string {
	list := []string{}
	for _, check := range out.Checks {
		if check.Status != "pass" {
			list = append(list, check.ID)
		}
	}
	return list
}

func clockText(seconds float64) string {
	n := int(math.Round(math.Abs(seconds)))
	switch {
	case n >= 3600:
		return fmt.Sprintf("%dh %dm", n/3600, n%3600/60)
	case n >= 60:
		return fmt.Sprintf("%dm %ds", n/60, n%60)
	}
	return fmt.Sprintf("%ds", n)
}

func compareText(a, b *SliceInspect, settings int) string {
	more := func(less bool) string { return map[bool]string{true: "less", false: "more"}[less] }
	parts := []string{}
	if d := b.Summary.TimeS - a.Summary.TimeS; math.Abs(d) >= 1 {
		parts = append(parts, fmt.Sprintf("B takes %s %s", clockText(d), more(d < 0)))
	}
	if d := b.Summary.FilamentG - a.Summary.FilamentG; math.Abs(d) >= 0.01 {
		parts = append(parts, fmt.Sprintf("B uses %.2f g %s filament", math.Abs(d), more(d < 0)))
	}
	if d := b.Summary.Layers - a.Summary.Layers; d != 0 {
		parts = append(parts, fmt.Sprintf("B has %d %s layers", max(d, -d), map[bool]string{true: "fewer", false: "more"}[d < 0]))
	}
	if len(parts) == 0 {
		parts = append(parts, "Time, filament and layers are the same")
	}
	return strings.Join(parts, ". ") + fmt.Sprintf(". %d settings differ.", settings)
}

func (s *Server) compareSlices(w http.ResponseWriter, r *http.Request) {
	j := s.job(w, r)
	if j == nil {
		return
	}
	to := cmpOr(r.URL.Query().Get("to"), r.URL.Query().Get("other"))
	if to == "" {
		fail(w, 400, "http_invalid", "Pass other=<slice id> to compare against.")
		return
	}
	other := s.otherJob(w, r, to)
	if other == nil {
		return
	}
	a, err := s.inspectJob(j)
	if err != nil {
		failInspect(w, err)
		return
	}
	b, err := s.inspectJob(other)
	if err != nil {
		failInspect(w, err)
		return
	}
	settings := s.settingDiffs(gcodeConfig(j.OutputPath("gcode")), gcodeConfig(other.OutputPath("gcode")))
	out := SliceCompare{A: j.ID, B: other.ID, Summary: compareText(a, b, len(settings)), SettingsTotal: len(settings), Settings: settings[:min(len(settings), maxSettingDiffs)],
		Warnings: diffLists(a.Warnings, b.Warnings), Checks: diffLists(a.failed(), b.failed()), Features: map[string]delta{}, Deltas: map[string]delta{
			"time_s":              pair(val(a.Summary.TimeS), val(b.Summary.TimeS)),
			"filament_g":          pair(val(a.Summary.FilamentG), val(b.Summary.FilamentG)),
			"filament_mm":         pair(val(a.Summary.FilamentMM), val(b.Summary.FilamentMM)),
			"filament_cost":       pair(a.Summary.Cost, b.Summary.Cost),
			"layer_count":         pair(val(float64(a.Summary.Layers)), val(float64(b.Summary.Layers))),
			"toolchanges":         pair(val(float64(a.Summary.Toolchanges)), val(float64(b.Summary.Toolchanges))),
			"travel_mm":           pair(val(a.Travel.LengthMM), val(b.Travel.LengthMM)),
			"support_mm3":         pair(val(a.Support.Volume), val(b.Support.Volume)),
			"max_flow":            pair(val(a.Envelope.MaxFlow), val(b.Envelope.MaxFlow)),
			"hotspot_count":       pair(val(float64(a.HotspotCount)), val(float64(b.HotspotCount))),
			"curved_top_area_mm2": pair(a.Nonplanar.Curved, b.Nonplanar.Curved),
			"min_clearance_mm":    pair(a.Nonplanar.Clearance, b.Nonplanar.Clearance),
		}}
	times := [2]map[string]float64{{}, {}}
	for i, side := range []*SliceInspect{a, b} {
		for _, f := range side.Features {
			times[i][f.Feature] = f.TimeS
			out.Features[f.Feature] = delta{}
		}
	}
	for name := range out.Features {
		out.Features[name] = pair(val(times[0][name]), val(times[1][name]))
	}
	writeJSON(w, 200, out)
}

func failInspect(w http.ResponseWriter, err error) {
	if errors.Is(err, errNoMoves) {
		fail(w, 404, "toolpath_preview_data_isnt")
		return
	}
	fail(w, 500, "http_internal", err.Error())
}
