package main

import (
	"cmp"
	"encoding/json"
	"fmt"
	"net/url"
	"path/filepath"
	"slices"
	"strconv"
	"strings"
	"time"
)

type mcpDoc = map[string]json.RawMessage

type mcpPlate struct {
	id, name string
	revision uint64
	doc      mcpDoc
	objects  []mcpDoc
}

type mcpInstance struct {
	ID        int             `json:"id"`
	X         float64         `json:"x"`
	Y         float64         `json:"y"`
	Z         *float64        `json:"z,omitempty"`
	RotZ      float64         `json:"rotZ"`
	Printable *bool           `json:"printable,omitempty"`
	Native    json.RawMessage `json:"native,omitempty"`
}

func mcpGet[T any](from mcpDoc, name string) T {
	var v T
	_ = json.Unmarshal(from[name], &v)
	return v
}

func mcpSet(into mcpDoc, name string, value any) { into[name] = must(json.Marshal(value)) }

func mcpReadPlate(record json.RawMessage) (*mcpPlate, error) {
	var in struct {
		Meta mcpProjectMeta `json:"meta"`
		Doc  mcpDoc         `json:"doc"`
	}
	if json.Unmarshal(record, &in) != nil || in.Doc == nil {
		return nil, mcpBad("project_unreadable", "projects action=get verbose=true", "this project can't be read")
	}
	return &mcpPlate{id: in.Meta.ID, name: in.Meta.Name, revision: in.Meta.Revision, doc: in.Doc, objects: mcpGet[[]mcpDoc](in.Doc, "objects")}, nil
}

var mcpAppOnly = map[string]string{"volumes": "extra parts or modifiers", "native": "project geometry", "project": "project geometry", "paint": "painted areas", "brimEars": "brim ears", "layerProfile": "a layer height profile", "units": "a unit conversion"}

func mcpBlocked(object mcpDoc) string {
	for _, key := range sortedKeys(mcpAppOnly) {
		if raw := string(object[key]); raw != "" && raw != "null" && raw != "[]" && raw != "{}" {
			return mcpAppOnly[key]
		}
	}
	return ""
}

func (p *mcpPlate) summary() map[string]any {
	type place struct {
		X    float64 `json:"x"`
		Y    float64 `json:"y"`
		RotZ float64 `json:"rot_z,omitempty"`
	}
	objects := []map[string]any{}
	for _, o := range p.objects {
		row := map[string]any{"id": mcpGet[int](o, "id"), "name": mcpGet[string](o, "name")}
		places := []place{}
		for _, at := range mcpGet[[]mcpInstance](o, "instances") {
			places = append(places, place{r2(at.X), r2(at.Y), r2(at.RotZ)})
		}
		row["at"] = places
		if len(places) > 6 {
			row["at"], row["copies"] = places[:6], len(places)
		}
		if scale := mcpGet[[]float64](o, "scale"); slices.ContainsFunc(scale, func(v float64) bool { return v != 1 }) {
			row["scale"] = scale
		}
		for key, name := range map[string]string{"rotX": "rot_x", "rotY": "rot_y"} {
			if v := mcpGet[float64](o, key); v != 0 {
				row[name] = r2(v)
			}
		}
		if v := mcpGet[int](o, "extruder"); v > 1 {
			row["extruder"] = v
		}
		if v := mcpGet[mcpDoc](o, "settings"); len(v) > 0 {
			row["settings"] = v
		}
		if why := mcpBlocked(o); why != "" {
			row["has"] = why
		}
		objects = append(objects, row)
	}
	names := mcpGet[struct {
		Printer   struct{ Name string }
		Process   struct{ Name string }
		Slots     []struct{ Filament, Tray, Colour string }
		Filaments []struct{ ID, Name string }
	}](p.doc, "profileSnapshots")
	out := map[string]any{"project": p.id, "name": p.name, "revision": p.revision, "plate": max(1, mcpGet[int](p.doc, "plateIndex")), "plates": max(1, len(mcpGet[[]mcpDoc](p.doc, "projectPlates"))),
		"printer": cmp.Or(names.Printer.Name, mcpGet[string](p.doc, "printer")), "process": cmp.Or(names.Process.Name, mcpGet[string](p.doc, "process")), "objects": objects}
	if len(names.Filaments) > 0 {
		filaments := []string{}
		for _, f := range names.Filaments {
			filaments = append(filaments, f.Name)
		}
		out["filaments"] = filaments
	}
	if dirty := mcpGet[map[string]mcpDoc](p.doc, "dirty"); len(dirty["process"])+len(dirty["machine"]) > 0 {
		out["changed_settings"] = dirty
	}
	return out
}

func mcpWorkspace(a *mcpAPI, in mcpArgs) (any, error) {
	id := ""
	if name := in.text("project"); name != "" {
		p, err := a.project(name, false)
		if err != nil {
			return nil, err
		}
		id = p.ID
	}
	action := in.or("action", "get")
	var boot struct {
		Project string                  `json:"project"`
		Record  json.RawMessage         `json:"record"`
		Drafts  []resumedDraft          `json:"drafts"`
		Tab     string                  `json:"tab"`
		Slices  map[string]resumedSlice `json:"slices"`
	}
	if err := a.get("/api/v1/workspace"+mcpQuery("project", id), &boot); err != nil {
		return nil, err
	}
	if boot.Project == "" {
		return nil, mcpBad("workspace_empty", "projects action=list", "choose a project by name or ID")
	}
	switch action {
	case "edit":
		return a.editPlate(in, boot.Project)
	case "slice":
		return a.slicePlate(in, boot.Project)
	}
	if in.on("verbose") {
		return boot, nil
	}
	plate, err := mcpReadPlate(boot.Record)
	if err != nil {
		return nil, err
	}
	out := plate.summary()
	if boot.Tab != "" {
		out["tab"] = boot.Tab
	}
	if len(boot.Slices) > 0 {
		jobs := map[string]string{}
		for index, slice := range boot.Slices {
			jobs[index] = slice.Job
		}
		out["job_id_by_plate"] = jobs
	}
	var lease struct {
		Held   bool        `json:"held"`
		Holder leaseHolder `json:"holder"`
	}
	if a.get("/api/v1/project-leases/"+url.PathEscape(boot.Project), &lease) == nil && lease.Held {
		out["being_edited_on"] = cmp.Or(lease.Holder.Label, "another device")
	}
	return out, nil
}

const mcpEditText = `Applied in order:
{op:"add", sha256+filename|url|file_path, x, y, copies, scale, extruder}
{op:"update", object:id or name, x, y, z, rot_x, rot_y, rot_z, scale, copies, extruder, name, settings:{key:value or null}}
{op:"remove", object}
{op:"settings", process:{key:value or null}, machine:{}}
{op:"process", name}
{op:"arrange"}`

func (a *mcpAPI) record(id string) (*mcpPlate, error) {
	var record json.RawMessage
	if err := a.get("/api/v1/projects/"+url.PathEscape(id), &record); err != nil {
		return nil, err
	}
	return mcpReadPlate(record)
}

func (a *mcpAPI) editPlate(in mcpArgs, id string) (any, error) {
	if err := in.need("edits"); err != nil {
		return nil, err
	}
	edits := []mcpArgs{}
	for _, edit := range mcpGet[[]mcpDoc](mcpDoc(in), "edits") {
		edits = append(edits, mcpArgs(edit))
	}
	if len(edits) == 0 {
		return nil, mcpBad("argument_missing", "call again with at least one edit", "edits is empty")
	}
	files := map[int]SpecFile{}
	for i, edit := range edits {
		if edit.text("op") != "add" {
			continue
		}
		if edit.has("file_path") && !a.files {
			return nil, mcpBad("no_shared_files", mcpRemoteFiles, "file_path only works with the stdio server")
		}
		file, err := a.model(edit)
		if err != nil {
			return nil, err
		}
		if err := a.do("POST", "/api/v1/assets/missing", map[string][]string{"sha256": {file.SHA256}}, nil, nil); err != nil {
			return nil, err
		}
		files[i] = file
	}
	session := map[string]string{sessionHeader: mcpSession}
	lease := "/api/v1/project-leases/" + url.PathEscape(id)
	if in.on("take_over") {
		if err := a.do("POST", lease, map[string]any{"session": mcpSession, "label": "AI agent", "take": true}, nil, nil); err != nil {
			return nil, err
		}
		defer a.do("POST", lease+"/release", map[string]string{"session": mcpSession}, nil, nil)
	}
	for attempt := 0; ; attempt++ {
		plate, err := a.record(id)
		if err != nil {
			return nil, err
		}
		notes := []string{}
		for i, edit := range edits {
			note, err := a.applyEdit(plate, edit, files[i])
			if err != nil {
				problem := *mcpProblemOf(err)
				problem.Message = fmt.Sprintf("edit %d: %s. Nothing was changed", i+1, strings.TrimSuffix(problem.Message, "."))
				return nil, &problem
			}
			if note != "" {
				notes = append(notes, note)
			}
		}
		mcpSet(plate.doc, "objects", plate.objects)
		count := len(plate.objects)
		for _, other := range mcpGet[[]mcpDoc](plate.doc, "projectPlates") {
			if mcpGet[int](other, "index") != mcpGet[int](plate.doc, "plateIndex") {
				count += len(mcpGet[[]mcpDoc](other, "objects"))
			}
		}
		record := map[string]any{"doc": plate.doc, "meta": map[string]any{"name": plate.name, "objects": count, "savedAt": time.Now().UnixMilli()}}
		var saved struct {
			Revision uint64 `json:"revision"`
		}
		err = a.do("PUT", "/api/v1/projects/"+url.PathEscape(id), a.operation(map[string]any{"expectedRevision": plate.revision, "record": record}), session, &saved)
		if err != nil {
			if attempt < 3 && mcpProblemOf(err).Code == "revision_conflict" {
				continue
			}
			return nil, err
		}
		plate.revision = saved.Revision
		out := plate.summary()
		if len(notes) > 0 {
			out["notes"] = notes
		}
		out["next"] = "workspace action=slice"
		return out, nil
	}
}

func (p *mcpPlate) object(name string) (int, error) {
	known, partial := []string{}, []int{}
	for i, o := range p.objects {
		label, id := mcpGet[string](o, "name"), strconv.Itoa(mcpGet[int](o, "id"))
		if id == name || strings.EqualFold(label, name) {
			return i, nil
		}
		if strings.Contains(strings.ToLower(label), strings.ToLower(name)) {
			partial = append(partial, i)
		}
		known = append(known, id+" "+label)
	}
	if len(partial) == 1 && name != "" {
		return partial[0], nil
	}
	return 0, &mcpProblem{Message: fmt.Sprintf("no single object matches %q", name), Code: "object_unknown", Known: known, Next: "use an object id"}
}

func (p *mcpPlate) nextID() int {
	top := 0
	walk := func(objects []mcpDoc) {
		for _, o := range objects {
			top = max(top, mcpGet[int](o, "id"))
			for _, at := range mcpGet[[]mcpInstance](o, "instances") {
				top = max(top, at.ID)
			}
			for _, v := range mcpGet[[]struct{ ID int }](o, "volumes") {
				top = max(top, v.ID)
			}
		}
	}
	walk(p.objects)
	for _, plate := range mcpGet[[]mcpDoc](p.doc, "projectPlates") {
		walk(mcpGet[[]mcpDoc](plate, "objects"))
	}
	return top + 1
}

func mcpMerge(into mcpDoc, change mcpDoc) mcpDoc {
	if into == nil {
		into = mcpDoc{}
	}
	for key, value := range change {
		if string(value) == "null" {
			delete(into, key)
		} else {
			into[key] = value
		}
	}
	return into
}

func mcpScale(raw json.RawMessage) ([]float64, error) {
	var one float64
	if json.Unmarshal(raw, &one) == nil && one > 0 {
		return []float64{one, one, one}, nil
	}
	var all []float64
	if json.Unmarshal(raw, &all) == nil && len(all) == 3 && all[0] > 0 && all[1] > 0 && all[2] > 0 {
		return all, nil
	}
	return nil, mcpBad("argument_invalid", "scale 1.5, or [1,1,2]", "scale must be above 0")
}

func (a *mcpAPI) applyEdit(p *mcpPlate, edit mcpArgs, file SpecFile) (string, error) {
	switch op := edit.text("op"); op {
	case "add":
		return a.addObject(p, edit, file)
	case "update", "remove":
		target := edit.text("object")
		if target == "" {
			target = strings.Trim(string(edit["object"]), `"`)
		}
		at, err := p.object(target)
		if err != nil {
			return "", err
		}
		if op == "remove" {
			p.objects = slices.Delete(p.objects, at, at+1)
			return "", nil
		}
		return "", p.update(p.objects[at], edit)
	case "settings":
		dirty := mcpGet[map[string]mcpDoc](p.doc, "dirty")
		if dirty == nil {
			dirty = map[string]mcpDoc{}
		}
		for _, side := range []string{"process", "machine"} {
			dirty[side] = mcpMerge(dirty[side], mcpGet[mcpDoc](mcpDoc(edit), side))
		}
		mcpSet(p.doc, "dirty", dirty)
		return "", nil
	case "process":
		lib, err := a.library()
		if err != nil {
			return "", err
		}
		id, err := mcpRecordID("process", edit.text("name"), lib.Processes)
		if err != nil {
			return "", err
		}
		record, err := a.editRecord(mcpArgs{"kind": json.RawMessage(`"process"`), "name": must(json.Marshal(id))}, "record")
		if err != nil {
			return "", err
		}
		mcpSet(p.doc, "process", id)
		if snapshots := mcpGet[mcpDoc](p.doc, "profileSnapshots"); snapshots != nil {
			mcpSet(snapshots, "process", record)
			mcpSet(p.doc, "profileSnapshots", snapshots)
		}
		return "", nil
	case "arrange":
		return "", a.arrangePlate(p)
	default:
		return "", mcpBad("argument_invalid", "op is add, update, remove, settings, process or arrange", "unknown op %q", op)
	}
}

func (a *mcpAPI) addObject(p *mcpPlate, edit mcpArgs, file SpecFile) (string, error) {
	id, key, scale := p.nextID(), "sha256-"+file.SHA256, []float64{1, 1, 1}
	if edit.has("scale") {
		var err error
		if scale, err = mcpScale(edit["scale"]); err != nil {
			return "", err
		}
	}
	object := mcpDoc{}
	for name, value := range map[string]any{"id": id, "name": file.Name, "rotX": 0, "rotY": 0, "scale": scale, "extruder": max(1, edit.whole("extruder", 1)), "settings": mcpDoc{}, "source": key} {
		mcpSet(object, name, value)
	}
	copies, note := max(1, min(edit.whole("copies", 1), 200)), ""
	places := []mcpInstance{}
	for i := range copies {
		places = append(places, mcpInstance{ID: id + 1 + i, X: edit.number("x", 0), Y: edit.number("y", 0)})
	}
	mcpSet(object, "instances", places)
	kept := p.objects
	p.objects = append(slices.Clone(kept), object)
	files := mcpGet[map[string]string](p.doc, "files")
	if files == nil {
		files = map[string]string{}
	}
	files[key] = file.Name
	mcpSet(p.doc, "files", files)
	if copies > 1 || !edit.has("x") || !edit.has("y") {
		alone := *p
		alone.objects = []mcpDoc{object}
		if err := a.arrangePlate(&alone); err != nil {
			return "", err
		}
		if len(kept) > 0 {
			note = file.Name + " was placed without looking at the other objects; add {op:\"arrange\"} if it overlaps"
		}
	}
	return note, nil
}

func (p *mcpPlate) update(object mcpDoc, edit mcpArgs) error {
	for key, field := range map[string]string{"rot_x": "rotX", "rot_y": "rotY", "extruder": "extruder", "name": "name"} {
		if edit.has(key) {
			object[field] = edit[key]
		}
	}
	if edit.has("scale") {
		scale, err := mcpScale(edit["scale"])
		if err != nil {
			return err
		}
		mcpSet(object, "scale", scale)
	}
	if edit.has("settings") {
		mcpSet(object, "settings", mcpMerge(mcpGet[mcpDoc](object, "settings"), mcpGet[mcpDoc](mcpDoc(edit), "settings")))
	}
	places := mcpGet[[]mcpInstance](object, "instances")
	if len(places) == 0 {
		return nil
	}
	first := &places[0]
	dx, dy := edit.number("x", first.X)-first.X, edit.number("y", first.Y)-first.Y
	for i := range places {
		places[i].X, places[i].Y = places[i].X+dx, places[i].Y+dy
		if edit.has("rot_z") {
			places[i].RotZ = edit.number("rot_z", 0)
		}
		if edit.has("z") {
			places[i].Z = ptr(edit.number("z", 0))
		}
	}
	if edit.has("copies") {
		want, next := max(1, min(edit.whole("copies", 1), 200)), p.nextID()
		for len(places) < want {
			copy := places[len(places)-1]
			copy.ID, copy.X, copy.Native = next, copy.X+5, nil
			places, next = append(places, copy), next+1
		}
		places = places[:want]
	}
	mcpSet(object, "instances", places)
	return nil
}

func (p *mcpPlate) spec() (SliceSpec, error) {
	spec := SliceSpec{Printer: &ProfileRef{Name: mcpGet[string](p.doc, "printer")}, Settings: map[string]json.RawMessage{}, Filename: presetFileName(p.name[:min(len(p.name), 200)])}
	if process := mcpGet[string](p.doc, "process"); process != "" {
		spec.Process = &ProfileRef{Name: process}
	}
	if own := mcpGet[[]string](p.doc, "filamentSlots"); len(own) > 0 {
		spec.Filaments = &FilamentRefs{}
		for _, id := range own {
			spec.Filaments.List = append(spec.Filaments.List, ProfileRef{Name: id})
		}
	}
	dirty := mcpGet[map[string]mcpDoc](p.doc, "dirty")
	for _, side := range []string{"machine", "process"} {
		for key, value := range dirty[side] {
			spec.Settings[key] = value
		}
	}
	files, used := mcpGet[map[string]string](p.doc, "files"), map[string]string{}
	entries := []map[string]any{}
	if raw := string(p.doc["project"]); raw != "" && raw != "null" {
		return spec, mcpBad("app_only", "ask the user to press Slice, then workspace action=get gives the job id", "this plate is a 3MF project, which only the app can slice in place")
	}
	for _, o := range p.objects {
		name := mcpGet[string](o, "name")
		if why := mcpBlocked(o); why != "" {
			return spec, mcpBad("app_only", "ask the user to press Slice, then workspace action=get gives the job id", "%s has %s, which only the app can slice", name, why)
		}
		key := mcpGet[string](o, "source")
		file := used[key]
		if file == "" {
			ext := cmp.Or(filepath.Ext(files[key]), filepath.Ext(name), ".stl")
			file = fmt.Sprintf("object-%d%s", len(used)+1, strings.ToLower(ext))
			used[key] = file
			spec.Files = append(spec.Files, SpecFile{Name: file, SHA256: strings.TrimPrefix(key, "sha256-")})
		}
		scale := mcpGet[[]float64](o, "scale")
		if len(scale) != 3 {
			scale = []float64{1, 1, 1}
		}
		places := []map[string]any{}
		for _, at := range mcpGet[[]mcpInstance](o, "instances") {
			place := mcpPlace([]float64{mcpGet[float64](o, "rotX"), mcpGet[float64](o, "rotY"), at.RotZ}, 1)
			place["scale"] = scale
			z := 0.0
			if at.Z != nil {
				z = *at.Z
			}
			places = append(places, map[string]any{"transform": place, "x": at.X, "y": at.Y, "z": z, "printable": at.Printable == nil || *at.Printable})
		}
		entry := map[string]any{"file": file, "name": strings.TrimSuffix(name, filepath.Ext(name)), "extruder": max(1, mcpGet[int](o, "extruder")), "instances": places}
		if own := mcpGet[mcpDoc](o, "settings"); len(own) > 0 {
			settings := map[string]string{}
			for key, value := range own {
				text, err := configValue(key, value)
				if err != nil {
					return spec, mcpBad("argument_invalid", "list_profiles kind=settings", "%s: %v", key, err)
				}
				settings[key] = text
			}
			entry["settings"] = settings
		}
		if ranges := string(o["ranges"]); ranges != "" && ranges != "null" {
			entry["ranges"] = o["ranges"]
		}
		entries = append(entries, entry)
	}
	if len(entries) == 0 {
		return spec, mcpBad("plate_empty", "workspace action=edit with an add", "the plate is empty")
	}
	for _, e := range mcpGet[[]struct {
		Z          float64
		Type, Text string
	}](p.doc, "events") {
		event := strconv.FormatFloat(e.Z, 'f', -1, 64) + ":" + e.Type
		if e.Type == "custom" || e.Type == "change" {
			event += ":" + strings.ReplaceAll(e.Text, "\n", `\n`)
		}
		spec.Events = append(spec.Events, event)
	}
	spec.Plate = must(json.Marshal(map[string]any{"objects": entries}))
	return spec, nil
}

func (a *mcpAPI) arrangePlate(p *mcpPlate) error {
	spec, err := p.spec()
	if err != nil {
		return err
	}
	spec.Operation, spec.Events, spec.ArrangeRotation = "arrange", nil, ptr(false)
	placements, err := a.placements(spec)
	if err != nil {
		return err
	}
	for i, o := range p.objects {
		if i >= len(placements) {
			break
		}
		places := mcpGet[[]mcpInstance](o, "instances")
		for k, at := range placements[i].Instances {
			if k >= len(places) {
				break
			}
			if at.Plate == nil || *at.Plate != 1 {
				return mcpBad("plate_full", "remove objects or make them smaller", "not everything fits on one plate")
			}
			places[k].X, places[k].Y, places[k].RotZ = r2(at.X), r2(at.Y), r2(places[k].RotZ+at.Rot)
		}
		mcpSet(o, "instances", places)
	}
	return nil
}

func (a *mcpAPI) slicePlate(in mcpArgs, id string) (any, error) {
	plate, err := a.record(id)
	if err != nil {
		return nil, err
	}
	spec, err := plate.spec()
	if err != nil {
		return nil, err
	}
	view, raw, err := a.submit(spec, mcpWait(in, 25))
	if err != nil {
		return nil, err
	}
	if in.on("verbose") {
		return raw, nil
	}
	row := mcpSliceView(view, false)
	row.Model = plate.name
	return row, nil
}
