package main

import (
	"archive/zip"
	"bufio"
	"cmp"
	"context"
	"encoding/binary"
	"encoding/json"
	"encoding/xml"
	"fmt"
	"io"
	"math"
	"os"
	"path"
	"path/filepath"
	"strconv"
	"strings"

	"github.com/OrcaSlicer/OrcaSlicer/server/resolve"
)

type meshPoint [3]float64
type meshBounds struct {
	min, max meshPoint
	count    int
}

func (b *meshBounds) add(p meshPoint) error {
	for _, v := range p {
		if math.IsNaN(v) || math.IsInf(v, 0) {
			return fmt.Errorf("This model contains invalid (non-finite) vertex coordinates.")
		}
	}
	if b.count == 0 {
		b.min, b.max = p, p
	}
	for i, v := range p {
		if v < b.min[i] {
			b.min[i] = v
		}
		if v > b.max[i] {
			b.max[i] = v
		}
	}
	b.count++
	return nil
}

func meshVertices(ctx context.Context, file string, add func(meshPoint) error) error {
	f, err := os.Open(file)
	if err != nil {
		return err
	}
	defer f.Close()
	if strings.EqualFold(filepath.Ext(file), ".stl") {
		var header [84]byte
		n, _ := io.ReadFull(f, header[:])
		info, err := f.Stat()
		if err != nil {
			return err
		}
		if n == 84 && int64(84)+int64(binary.LittleEndian.Uint32(header[80:]))*50 == info.Size() {
			var triangle [50]byte
			triangles := bufio.NewReaderSize(f, 1<<20)
			for i := uint32(0); i < binary.LittleEndian.Uint32(header[80:]); i++ {
				if i%4096 == 0 && ctx.Err() != nil {
					return ctx.Err()
				}
				if _, err := io.ReadFull(triangles, triangle[:]); err != nil {
					return err
				}
				for j := 12; j < 48; j += 12 {
					var p meshPoint
					for k := range p {
						p[k] = float64(math.Float32frombits(binary.LittleEndian.Uint32(triangle[j+4*k:])))
					}
					if err := add(p); err != nil {
						return err
					}
				}
			}
			return nil
		}
		if _, err := f.Seek(0, 0); err != nil {
			return err
		}
	}
	reader := bufio.NewReaderSize(f, 64<<10)
	for n := 0; ; n++ {
		if n%4096 == 0 && ctx.Err() != nil {
			return ctx.Err()
		}
		line, err := reader.ReadSlice('\n')
		if err == bufio.ErrBufferFull {
			for err == bufio.ErrBufferFull {
				_, err = reader.ReadSlice('\n')
			}
			line = nil
		}
		if err != nil && err != io.EOF {
			return err
		}
		if fields := strings.Fields(string(line)); len(fields) >= 4 && (fields[0] == "v" || fields[0] == "vertex") {
			var p meshPoint
			for i := range p {
				v, perr := strconv.ParseFloat(fields[i+1], 64)
				if perr != nil {
					return perr
				}
				p[i] = v
			}
			if err := add(p); err != nil {
				return err
			}
		}
		if err == io.EOF {
			return nil
		}
	}
}

type modelTransform [12]float64

func transformValue(raw string) (modelTransform, error) {
	t := modelTransform{1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0}
	if raw == "" {
		return t, nil
	}
	fields := strings.Fields(raw)
	if len(fields) != 12 {
		return t, fmt.Errorf("Invalid object placement matrix in 3MF file.")
	}
	for i := range t {
		v, err := strconv.ParseFloat(fields[i], 64)
		if err != nil {
			return t, err
		}
		t[i] = v
	}
	return t, nil
}
func (t modelTransform) apply(p meshPoint) meshPoint {
	return meshPoint{p[0]*t[0] + p[1]*t[3] + p[2]*t[6] + t[9], p[0]*t[1] + p[1]*t[4] + p[2]*t[7] + t[10], p[0]*t[2] + p[1]*t[5] + p[2]*t[8] + t[11]}
}

func (t modelTransform) then(next modelTransform) modelTransform {
	var out modelTransform
	for r := 0; r < 4; r++ {
		for c := 0; c < 3; c++ {
			for k := 0; k < 3; k++ {
				out[r*3+c] += t[r*3+k] * next[k*3+c]
			}
			if r == 3 {
				out[r*3+c] += next[9+c]
			}
		}
	}
	return out
}

type modelComponent struct {
	ID        string `xml:"objectid,attr"`
	Path      string `xml:"path,attr"`
	Transform string `xml:"transform,attr"`
}
type modelVertex struct {
	X float32 `xml:"x,attr"`
	Y float32 `xml:"y,attr"`
	Z float32 `xml:"z,attr"`
}
type modelObject struct {
	ID         string           `xml:"id,attr"`
	Vertices   []modelVertex    `xml:"mesh>vertices>vertex"`
	Lists      []int            `xml:"mesh>vertices>vertexlist"`
	Components []modelComponent `xml:"components>component"`
}
type boundsModel struct {
	Unit    string        `xml:"unit,attr"`
	Objects []modelObject `xml:"resources>object"`
	byID    map[string]*modelObject
	Items   []struct {
		ID        string `xml:"objectid,attr"`
		Transform string `xml:"transform,attr"`
		Printable string `xml:"printable,attr"`
	} `xml:"build>item"`
}
type namedBounds struct {
	name       string
	buildIndex int
	box        meshBounds
}

func projectBounds(ctx context.Context, parts modelParts, file string, includeNonPrintable ...bool) ([]namedBounds, error) {
	z, err := openProject(ctx, file)
	if err != nil {
		return nil, err
	}
	defer z.Close()
	entries := map[string]*zip.File{}
	for _, f := range z.File {
		entries[strings.ToLower(path.Clean("/"+f.Name))] = f
	}
	read := func(name string, out any) error {
		f := entries[strings.ToLower(path.Clean("/"+name))]
		if f == nil {
			return fmt.Errorf("Missing 3MF model part: %s", name)
		}
		return z.decode(f, projectEntryLimit+1, out)
	}
	root := "/3D/3dmodel.model"
	var rels struct {
		Items []struct {
			Target string `xml:"Target,attr"`
			Type   string `xml:"Type,attr"`
		} `xml:"Relationship"`
	}
	if err := read("/_rels/.rels", &rels); err == nil {
		for _, r := range rels.Items {
			if strings.HasSuffix(r.Type, "/3dmodel") {
				root = r.Target
				break
			}
		}
	}
	models := map[string]*boundsModel{}
	load := func(name string) (*boundsModel, error) {
		name = path.Clean("/" + name)
		if m := models[name]; m != nil {
			return m, nil
		}
		f := entries[strings.ToLower(name)]
		if f == nil {
			return nil, fmt.Errorf("Missing 3MF model part: %s", name)
		}
		var m boundsModel
		lists, err := parts.read(z, f, func(d *xml.Decoder) error {
			m = boundsModel{}
			return d.Decode(&m)
		})
		if err != nil {
			return nil, err
		}
		m.byID = make(map[string]*modelObject, len(m.Objects))
		for i := range m.Objects {
			o := &m.Objects[i]
			for _, n := range o.Lists {
				if n < 0 || n >= len(lists) {
					continue
				}
				if len(o.Vertices) == 0 {
					o.Vertices = lists[n]
				} else {
					o.Vertices = append(o.Vertices, lists[n]...)
				}
			}
			if m.byID[o.ID] == nil {
				m.byID[o.ID] = o
			}
		}
		models[name] = &m
		return &m, nil
	}
	m, err := load(root)
	if err != nil {
		return nil, err
	}
	unitScale, ok := map[string]float64{"": 1, "micron": 0.001, "millimeter": 1, "centimeter": 10, "inch": 25.4, "foot": 304.8, "meter": 1000}[m.Unit]
	if !ok {
		return nil, fmt.Errorf("Unsupported measurement unit in 3MF file: %s", m.Unit)
	}
	names := map[string]string{}
	var settings struct {
		Objects []struct {
			ID       string `xml:"id,attr"`
			Metadata []struct {
				Key   string `xml:"key,attr"`
				Value string `xml:"value,attr"`
			} `xml:"metadata"`
		} `xml:"object"`
	}
	if err := read("/Metadata/model_settings.config", &settings); err == nil {
		for _, o := range settings.Objects {
			for _, meta := range o.Metadata {
				if meta.Key == "name" {
					names[o.ID] = singleLine(meta.Value)
				}
			}
		}
	}
	object := func(part, id string) (*modelObject, error) {
		m, err := load(part)
		if err != nil {
			return nil, err
		}
		if o := m.byID[id]; o != nil {
			return o, nil
		}
		return nil, fmt.Errorf("Hmm, this 3MF is missing an object: %s", id)
	}
	componentPart := func(part string, c modelComponent) string {
		if c.Path == "" || strings.HasPrefix(c.Path, "/") {
			return cmp.Or(c.Path, part)
		}
		return path.Join(path.Dir(part), c.Path)
	}
	type expansion struct{ copies, vertices, depth int }
	tooMany := projectTooLarge("Whoa — this 3MF repeats its parts way too many times to handle.")
	sizes := map[*modelObject]*expansion{}
	var measure func(string, string, int) (*expansion, error)
	measure = func(part, id string, depth int) (*expansion, error) {
		o, err := object(part, id)
		if err != nil {
			return nil, err
		}
		size, seen := sizes[o]
		if seen && size == nil {
			return nil, fmt.Errorf("Hmm, a part in this 3MF tries to contain itself!")
		}
		if !seen {
			sizes[o] = nil
			size = &expansion{copies: 1, vertices: len(o.Vertices)}
			for _, c := range o.Components {
				if depth >= projectNestingLimit {
					return nil, fmt.Errorf("Whoa — the parts in this 3MF are nested way too deep!")
				}
				inner, err := measure(componentPart(part, c), c.ID, depth+1)
				if err != nil {
					return nil, err
				}
				size.copies += inner.copies
				size.vertices += inner.vertices
				size.depth = max(size.depth, inner.depth+1)
				if size.copies > projectCopyLimit || size.vertices > projectExpandedLimit {
					return nil, tooMany
				}
			}
			sizes[o] = size
		}
		if depth+size.depth > projectNestingLimit {
			return nil, fmt.Errorf("Whoa — the parts in this 3MF are nested way too deep!")
		}
		return size, nil
	}
	var collect func(string, string, modelTransform, *meshBounds) error
	collect = func(part, id string, placed modelTransform, b *meshBounds) error {
		o, err := object(part, id)
		if err != nil {
			return err
		}
		for i, v := range o.Vertices {
			if i%4096 == 0 && ctx.Err() != nil {
				return ctx.Err()
			}
			p := placed.apply(meshPoint{float64(v.X), float64(v.Y), float64(v.Z)})
			for axis := range p {
				p[axis] *= unitScale
			}
			if err := b.add(p); err != nil {
				return err
			}
		}
		for _, c := range o.Components {
			t, err := transformValue(c.Transform)
			if err != nil {
				return err
			}
			if err := collect(componentPart(part, c), c.ID, t.then(placed), b); err != nil {
				return err
			}
		}
		return ctx.Err()
	}
	copies, vertices := 0, 0
	out := []namedBounds{}
	for buildIndex, item := range m.Items {
		if item.Printable == "0" && (len(includeNonPrintable) == 0 || !includeNonPrintable[0]) {
			continue
		}
		t, err := transformValue(item.Transform)
		if err != nil {
			return nil, err
		}
		name := names[item.ID]
		if name == "" {
			name = "Object " + item.ID
		}
		b := namedBounds{name: name, buildIndex: buildIndex}
		size, err := measure(root, item.ID, 0)
		if err != nil {
			return nil, err
		}
		copies, vertices = copies+size.copies, vertices+size.vertices
		if copies > projectCopyLimit || vertices > projectExpandedLimit {
			return nil, tooMany
		}
		if err := collect(root, item.ID, t, &b.box); err != nil {
			return nil, err
		}
		out = append(out, b)
	}
	return out, nil
}

type outsideBedError struct{ name, extent string }

func (e outsideBedError) Error() string {
	return newFailure("outside_build_plate", e.name, e.extent).Error
}

func validatePlateBounds(ctx context.Context, parts modelParts, dir string, req JobRequest, machine *resolve.Preset, rawPlate string) error {
	area := stringList(machine.Config["printable_area"])
	if raw := stringValue(machine.Config["printable_area"]); raw != "" {
		area = strings.Split(raw, ",")
	}
	for _, o := range req.Overrides {
		if o[0] == "printable_area" && o[1] != "" {
			area = strings.Split(o[1], ",")
		}
	}
	bed := meshBounds{}
	for _, s := range area {
		xy := strings.Split(s, "x")
		if len(xy) != 2 {
			return fmt.Errorf("Invalid print bed dimensions in printer profile.")
		}
		x, e1 := strconv.ParseFloat(xy[0], 64)
		y, e2 := strconv.ParseFloat(xy[1], 64)
		if e1 != nil || e2 != nil {
			return fmt.Errorf("Invalid print bed dimensions in printer profile.")
		}
		if err := bed.add(meshPoint{x, y, 0}); err != nil {
			return err
		}
	}
	if bed.count < 3 {
		return fmt.Errorf("Printer profile is missing print bed dimensions.")
	}
	check := func(name string, b meshBounds) error {
		if b.count == 0 {
			return fmt.Errorf("%s: model has no vertices", name)
		}
		const tolerance = 1e-3
		if b.min[0] < bed.min[0]-tolerance || b.min[1] < bed.min[1]-tolerance || b.max[0] > bed.max[0]+tolerance || b.max[1] > bed.max[1]+tolerance {
			return outsideBedError{name, fmt.Sprintf("Model XY [%.3f, %.3f]–[%.3f, %.3f], printable area [%.3f, %.3f]–[%.3f, %.3f]", b.min[0], b.min[1], b.max[0], b.max[1], bed.min[0], bed.min[1], bed.max[0], bed.max[1])}
		}
		return nil
	}
	if rawPlate == "" {
		if strings.EqualFold(filepath.Ext(req.Files[0]), ".3mf") {
			objects, err := projectBounds(ctx, parts, filepath.Join(dir, req.Files[0]))
			if err != nil {
				return err
			}
			layout, err := readProjectLayout(ctx, parts, filepath.Join(dir, req.Files[0]))
			if err != nil {
				return err
			}
			deleted := map[int]bool{}
			if req.Edits {
				if deleted, rawPlate, err = projectEditBounds(ctx, parts, dir, req.Files[0], req.PlateIndex); err != nil {
					return err
				}
			}
			var shift [2]float64
			if !layout.HasConfig && req.PlateIndex == 0 {
				var assembly meshBounds
				for _, o := range objects {
					if o.box.count > 0 {
						if err := assembly.add(o.box.min); err != nil {
							return err
						}
						if err := assembly.add(o.box.max); err != nil {
							return err
						}
					}
				}
				for axis := range shift {
					shift[axis] = (bed.min[axis] + bed.max[axis] - assembly.min[axis] - assembly.max[axis]) / 2
				}
			}
			for _, o := range objects {
				if deleted[o.buildIndex] {
					continue
				}
				for axis := range shift {
					o.box.min[axis] += shift[axis]
					o.box.max[axis] += shift[axis]
				}
				if req.PlateIndex > 0 {
					if layout.Membership[o.buildIndex] != req.PlateIndex {
						continue
					}
					origin := layout.origin(req.PlateIndex)
					for axis := 0; axis < 2; axis++ {
						o.box.min[axis] -= origin[axis]
						o.box.max[axis] -= origin[axis]
					}
				}
				if err := check(o.name, o.box); err != nil {
					return err
				}
			}
			if rawPlate == "" {
				return nil
			}
		}
		if rawPlate == "" && !strings.EqualFold(filepath.Ext(req.Files[0]), ".3mf") && !unreadableMesh(req.Files[0]) {
			b := meshBounds{}
			if err := meshVertices(ctx, filepath.Join(dir, req.Files[0]), b.add); err != nil {
				return err
			}
			for i := 0; i < 2; i++ {
				shift := (bed.min[i] + bed.max[i] - b.min[i] - b.max[i]) / 2
				b.min[i] += shift
				b.max[i] += shift
			}
			return check(req.Files[0], b)
		}
		if rawPlate == "" {
			return nil
		}
	}
	type placement struct {
		Printable *bool   `json:"printable"`
		X         float64 `json:"x"`
		Y         float64 `json:"y"`
		Rot       float64 `json:"rot"`
	}
	var plate struct {
		Objects []struct {
			placement
			File      string        `json:"file"`
			Name      string        `json:"name"`
			Instances []placement   `json:"instances"`
			Volumes   []plateVolume `json:"volumes"`
		} `json:"objects"`
	}
	if err := json.Unmarshal([]byte(rawPlate), &plate); err != nil {
		return err
	}
	boxes := map[string]*meshBounds{}
	shapes := map[string][]float64{}
	shapeOf := func(file string, volumes []plateVolume) string {
		key, _ := json.Marshal([]any{file, volumes})
		return string(key)
	}
	boxKey := func(shape string, rot float64) string { return fmt.Sprint(rot, shape) }
	for i := range plate.Objects {
		o := &plate.Objects[i]
		if len(o.Instances) == 0 {
			o.Instances = []placement{o.placement}
		}
		if unreadableMesh(o.File) || o.File == "" {
			continue
		}
		shape := shapeOf(o.File, o.Volumes)
		for _, p := range o.Instances {
			if key := boxKey(shape, p.Rot); (p.Printable == nil || *p.Printable) && boxes[key] == nil {
				boxes[key] = &meshBounds{}
				shapes[shape] = append(shapes[shape], p.Rot)
			}
		}
	}
	for _, o := range plate.Objects {
		if unreadableMesh(o.File) || o.File == "" {
			continue
		}
		name := o.Name
		if name == "" {
			name = o.File
		}
		shape := shapeOf(o.File, o.Volumes)
		if rots := shapes[shape]; len(rots) > 0 {
			turned := make([]*meshBounds, len(rots))
			for i, rot := range rots {
				turned[i] = boxes[boxKey(shape, rot)]
			}
			if err := turnedBounds(ctx, dir, o.File, o.Volumes, rots, turned); err != nil {
				return err
			}
			delete(shapes, shape)
		}
		for _, p := range o.Instances {
			if p.Printable != nil && !*p.Printable {
				continue
			}
			b := *boxes[boxKey(shape, p.Rot)]
			dx, dy := p.X-(b.min[0]+b.max[0])/2, p.Y-(b.min[1]+b.max[1])/2
			b.min[0] += dx
			b.max[0] += dx
			b.min[1] += dy
			b.max[1] += dy
			if err := check(name, b); err != nil {
				return err
			}
		}
	}
	return nil
}

type plateVolume struct {
	File      string          `json:"file"`
	Type      string          `json:"type"`
	Transform json.RawMessage `json:"transform"`
}

func turnedBounds(ctx context.Context, dir, file string, volumes []plateVolume, rots []float64, out []*meshBounds) error {
	turns := make([][2]float64, len(rots))
	for i, rot := range rots {
		angle := rot * math.Pi / 180
		turns[i] = [2]float64{math.Cos(angle), math.Sin(angle)}
	}
	add := func(v meshPoint) error {
		for i, t := range turns {
			c, s := t[0], t[1]
			if err := out[i].add(meshPoint{c*v[0] - s*v[1], s*v[0] + c*v[1], v[2]}); err != nil {
				return err
			}
		}
		return nil
	}
	if err := meshVertices(ctx, filepath.Join(dir, file), add); err != nil {
		return err
	}
	for _, v := range volumes {
		if v.Type != "" && v.Type != "part" {
			continue
		}
		m, err := volumeTransform(v.Transform)
		if err != nil {
			return err
		}
		if err := meshVertices(ctx, filepath.Join(dir, v.File), func(p meshPoint) error {
			return add(meshPoint{m[0]*p[0] + m[1]*p[1] + m[2]*p[2] + m[3], m[4]*p[0] + m[5]*p[1] + m[6]*p[2] + m[7], m[8]*p[0] + m[9]*p[1] + m[10]*p[2] + m[11]})
		}); err != nil {
			return err
		}
	}
	return nil
}

func volumeTransform(raw json.RawMessage) ([16]float64, error) {
	m := [16]float64{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}
	if len(raw) == 0 || string(raw) == "null" {
		return m, nil
	}
	var flat []float64
	var rows [][]float64
	if json.Unmarshal(raw, &flat) == nil && len(flat) == 16 {
		copy(m[:], flat)
		return m, nil
	}
	if json.Unmarshal(raw, &rows) == nil && len(rows) == 4 {
		for r, row := range rows {
			if len(row) != 4 {
				return m, fmt.Errorf("a volume transform is a row-major 4x4 matrix: 16 numbers or 4 rows of 4")
			}
			copy(m[4*r:], row)
		}
		return m, nil
	}
	return m, fmt.Errorf("a volume transform is a row-major 4x4 matrix: 16 numbers or 4 rows of 4")
}

func unreadableMesh(file string) bool {
	ext := strings.ToLower(filepath.Ext(file))
	return ext == ".step" || ext == ".stp" || ext == ".drc"
}
