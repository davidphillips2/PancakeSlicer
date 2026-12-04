package main

import (
	"bytes"
	"encoding/json"
	"errors"
	"fmt"
	"maps"
	"slices"
	"sort"
	"strconv"
	"strings"

	"github.com/OrcaSlicer/OrcaSlicer/server/resolve"
)

type ProfileRef struct {
	Name   string
	Inline map[string]json.RawMessage
}

func (p *ProfileRef) UnmarshalJSON(b []byte) error {
	b = bytes.TrimSpace(b)
	if len(b) > 0 && b[0] == '{' {
		return json.Unmarshal(b, &p.Inline)
	}
	if err := json.Unmarshal(b, &p.Name); err != nil || p.Name == "" {
		return errors.New("give a profile name or an inline profile object")
	}
	return nil
}

func (p ProfileRef) MarshalJSON() ([]byte, error) {
	if p.Inline != nil {
		return json.Marshal(p.Inline)
	}
	return json.Marshal(p.Name)
}

func (p *ProfileRef) label() string {
	if p.Inline != nil {
		if name := stringValue(p.Inline["name"]); name != "" {
			return name
		}
		return "inline profile"
	}
	return p.Name
}

type FilamentRefs struct {
	Loaded bool
	List   []ProfileRef
}

func (f *FilamentRefs) UnmarshalJSON(b []byte) error {
	var word string
	if json.Unmarshal(b, &word) == nil {
		if word != "loaded" {
			return errors.New(`filaments should be "loaded" or a list`)
		}
		f.Loaded = true
		return nil
	}
	return json.Unmarshal(b, &f.List)
}

func (f FilamentRefs) MarshalJSON() ([]byte, error) {
	if f.Loaded {
		return []byte(`"loaded"`), nil
	}
	return json.Marshal(f.List)
}

func (s *Server) specProfiles(req *JobRequest, spec *SliceSpec) error {
	settings := maps.Clone(spec.Settings)
	if settings == nil {
		settings = map[string]json.RawMessage{}
	}
	for key := range settings {
		if resolve.OptionKind(key) == "" || resolve.HiddenSetting(key) {
			return fmt.Errorf("unknown or unavailable setting %q", key)
		}
	}
	if spec.Method != "" && spec.Method != "auto" {
		found := false
		for _, method := range methodTable.Methods {
			if spec.Method == method.ID {
				key := "nonplanar_mode"
				if method.Target == "wave" {
					key = "nonplanar_wave"
				}
				settings[key], _ = json.Marshal(spec.Method)
				found = true
				break
			}
		}
		if !found {
			return fmt.Errorf("unknown method %q", spec.Method)
		}
	}
	in := spec.Library
	var lib *resolve.Library
	if in != nil && (spec.Printer != nil || spec.Process != nil || spec.Filaments != nil) {
		return errors.New("pass either library, or printer, process, and filaments")
	}
	if in == nil && spec.Printer != nil && spec.Printer.Inline == nil &&
		(spec.Process == nil || spec.Process.Inline == nil) &&
		(spec.Filaments == nil || !slices.ContainsFunc(spec.Filaments.List, func(f ProfileRef) bool { return f.Inline != nil })) {
		var err error
		lib, err = s.libraryDocument()
		if err != nil {
			return err
		}
		keys := sortedProfileIDs(lib.Printers)
		for _, id := range keys {
			p := lib.Printers[id]
			if p.Live() && (id == spec.Printer.Name || strings.EqualFold(p.Name, spec.Printer.Name)) {
				in = &resolve.Request{Printer: id, Print: p.Process}
				if spec.Process != nil {
					in.Print = ""
					for _, key := range sortedProfileIDs(lib.Processes) {
						item := lib.Processes[key]
						if item.Live() && (key == spec.Process.Name || strings.EqualFold(item.Name, spec.Process.Name)) {
							in.Print = key
							break
						}
					}
					if in.Print == "" {
						return fmt.Errorf("couldn't find process %q", spec.Process.Name)
					}
				}
				if in.Print == "" {
					for _, key := range sortedProfileIDs(lib.Processes) {
						if lib.Processes[key].Live() {
							in.Print = key
							break
						}
					}
				}
				if spec.Filaments == nil || spec.Filaments.Loaded {
					for _, slot := range p.Slots {
						in.Filaments = append(in.Filaments, slot.Filament)
						in.Slots = append(in.Slots, slot.ID)
					}
				} else {
					selection, err := selectFilamentSlots(lib, p, spec.Filaments.List)
					if err != nil {
						return err
					}
					libCopy, printerCopy := *lib, *p
					libCopy.Printers = maps.Clone(lib.Printers)
					printerCopy.Slots = slices.Clone(p.Slots)
					libCopy.Printers[id] = &printerCopy
					lib = &libCopy
					for _, slot := range selection {
						in.Filaments = append(in.Filaments, slot.Filament)
						in.Slots = append(in.Slots, slot.ID)
						printerCopy.Slots[p.SlotIndex(slot.ID)] = slot
					}
				}
				break
			}
		}
	}
	if in == nil {
		return s.directProfiles(req, spec, settings)
	}
	if lib == nil {
		var err error
		lib, err = s.libraryDocument()
		if err != nil {
			return err
		}
	}
	input := *in
	input.UsedSlots = nil
	var err error
	input.UsedSlots, err = jobUsedSlots(spec, len(input.Filaments), in.UsedSlots)
	if err != nil {
		return err
	}
	input.Saving = spec.Output == "3mf" && spec.Operation == ""
	input.PlateNonplanar = resolve.PlateNonplanar(s.jobPlateSettings(spec))
	if len(settings) > 0 {
		input.Project.Process = maps.Clone(input.Project.Process)
		if input.Project.Process == nil {
			input.Project.Process = map[string]json.RawMessage{}
		}
		maps.Copy(input.Project.Process, settings)
	}
	var resolved *resolve.SliceConfig
	if len(in.Filaments) == 0 && spec.Output == "3mf" && len(spec.Plate) == 0 && spec.Operation == "" {
		resolved, err = s.catalog.Meshing(lib, input)
	} else {
		resolved, err = s.catalog.Job(lib, input)
	}
	if err != nil {
		return err
	}
	req.Printer, req.Process, req.Filaments = resolved.Engine.Printer, resolved.Engine.Process, resolved.Engine.Filaments
	req.Library = &input
	encoded, err := json.Marshal(resolved.EngineValues())
	if err != nil {
		return err
	}
	req.Overrides, err = overrides(string(encoded))
	return err
}

func (s *Server) inlineVariant(ref *ProfileRef) string {
	if ref == nil {
		return ""
	}
	for _, name := range []string{ref.Name, firstText(ref.Inline["inherits"]), firstText(ref.Inline["name"])} {
		if s.catalog.VariantByID(name) != nil {
			return name
		}
		for _, id := range s.catalog.Order("printers") {
			for _, variant := range s.catalog.Printers[id].Variants {
				if name != "" && variant.Source.Name == name {
					return variant.ID
				}
			}
		}
	}
	nozzle, _ := strconv.ParseFloat(firstText(ref.Inline["nozzle_diameter"]), 64)
	return s.catalog.Variant(firstText(ref.Inline["printer_model"]), nozzle)
}

func (s *Server) profileProduct(kind string, ref *ProfileRef) string {
	if ref == nil {
		return ""
	}
	for _, name := range []string{ref.Name, firstText(ref.Inline["inherits"]), firstText(ref.Inline["name"])} {
		id := productID(name)
		if productOf(s.catalog, kind, id) != nil {
			return id
		}
		if kind == "filaments" {
			if into := s.catalog.FoldedInto(id); into != "" {
				return into
			}
		}
	}
	return ""
}

func inlineValues(raw map[string]json.RawMessage, ignored map[string]bool) map[string]json.RawMessage {
	values := map[string]json.RawMessage{}
	for key, value := range raw {
		canonical := resolve.CanonicalKey(key)
		if resolve.OptionKind(canonical) == "" || resolve.HiddenSetting(canonical) {
			if !orcaMeta.MatchString(key) {
				ignored[key] = true
			}
			continue
		}
		if _, exists := raw[canonical]; canonical != key && exists {
			continue
		}
		values[canonical] = resolve.CanonicalValue(canonical, value)
	}
	return values
}

func (s *Server) directProfiles(req *JobRequest, spec *SliceSpec, settings map[string]json.RawMessage) error {
	req.Printer = s.inlineVariant(spec.Printer)
	if req.Printer == "" {
		return errors.New("pick a library printer or a bundled printer variant")
	}
	ignored := map[string]bool{}
	values := inlineValues(spec.Printer.Inline, ignored)
	req.Process = s.profileProduct("prints", spec.Process)
	if req.Process == "" {
		if spec.Process != nil && (spec.Process.Inline == nil || firstText(spec.Process.Inline["inherits"]) != "") {
			return fmt.Errorf("couldn't find process %q", spec.Process.label())
		}
		if process := defaultPrintOn(s.catalog, req.Printer); process != nil {
			req.Process = process.Product
		}
	}
	if req.Process == "" {
		return errors.New("that printer doesn't have a default process—pick one explicitly")
	}
	if spec.Process != nil {
		maps.Copy(values, inlineValues(spec.Process.Inline, ignored))
	}
	if spec.Filaments != nil && spec.Filaments.Loaded {
		return errors.New("loaded filaments only work with a library printer")
	}
	var refs []ProfileRef
	if spec.Filaments != nil {
		refs = spec.Filaments.List
	}
	if len(refs) == 0 {
		refs = []ProfileRef{{Inline: map[string]json.RawMessage{"filament_type": json.RawMessage(`"PLA"`)}}}
	}
	if len(refs) > 16 {
		return errors.New("you can use up to 16 filaments")
	}
	var configs []map[string]json.RawMessage
	hasInline := false
	for _, ref := range refs {
		id := s.profileProduct("filaments", &ref)
		if id == "" && ref.Inline != nil {
			material := firstText(ref.Inline["filament_type"])
			for _, key := range s.catalog.Order("filaments") {
				p := s.catalog.Filaments[key]
				if strings.EqualFold(p.Type, material) && (id == "" || strings.HasPrefix(key, "Generic ") && !strings.HasPrefix(id, "Generic ")) {
					id = key
				}
			}
		}
		if id == "" {
			return fmt.Errorf("couldn't find filament %q", ref.label())
		}
		req.Filaments = append(req.Filaments, id)
		config := maps.Clone(s.catalog.Resolve("filaments", id, req.Printer).Config)
		if len(ref.Inline) > 0 {
			overrides := inlineValues(ref.Inline, ignored)
			maps.Copy(config, overrides)
			hasInline = hasInline || len(overrides) > 0
		}
		configs = append(configs, config)
	}
	if hasInline && !spec.embeddedProfiles {
		if s.cfg.Options == nil {
			return errors.New("filament option metadata isn't available right now")
		}
		assembled, err := resolve.AssembleFilamentConfig(configs, s.cfg.Options.plain)
		if err != nil {
			return err
		}
		maps.Copy(values, inlineValues(assembled, ignored))
	}
	if spec.embeddedProfiles {
		clear(values)
	}
	maps.Copy(values, settings)
	raw, err := json.Marshal(values)
	if err != nil {
		return err
	}
	req.Overrides, err = overrides(string(raw))
	for key := range ignored {
		req.IgnoredSettings = append(req.IgnoredSettings, key)
	}
	sort.Strings(req.IgnoredSettings)
	return err
}

func sortedProfileIDs[T any](records map[string]T) []string {
	ids := make([]string, 0, len(records))
	for id := range records {
		ids = append(ids, id)
	}
	sort.Strings(ids)
	return ids
}

func selectFilamentSlots(lib *resolve.Library, printer *resolve.Printer, refs []ProfileRef) ([]resolve.Slot, error) {
	if len(refs) == 0 || len(refs) > len(printer.Slots) {
		return nil, fmt.Errorf("pass 1 to %d filament profiles", len(printer.Slots))
	}
	ids := sortedProfileIDs(lib.Filaments)
	slots := make([]resolve.Slot, len(refs))
	used := map[string]bool{}
	for i, ref := range refs {
		for _, id := range ids {
			item := lib.Filaments[id]
			if item.Live() && (id == ref.Name || strings.EqualFold(item.Name, ref.Name)) {
				slots[i].Filament = id
				break
			}
		}
		if slots[i].Filament == "" {
			return nil, fmt.Errorf("couldn't find filament %q", ref.Name)
		}
		for _, slot := range printer.Slots {
			if !used[slot.ID] && lib.Filament(slot.Filament) == lib.Filament(slots[i].Filament) {
				slots[i], used[slot.ID] = slot, true
				break
			}
		}
	}
	for i := range slots {
		if slots[i].ID != "" {
			continue
		}
		for _, slot := range printer.Slots {
			if !used[slot.ID] {
				slot.Filament = slots[i].Filament
				slots[i], used[slot.ID] = slot, true
				break
			}
		}
	}
	return slots, nil
}
