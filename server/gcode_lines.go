package main

import (
	"bufio"
	"bytes"
	"container/list"
	"encoding/json"
	"io"
	"net/http"
	"sort"
	"strconv"
	"sync"
)

const (
	gcodeBlockLines    = 1024
	gcodeLineStride    = 64
	gcodeChunkCacheMax = 16 << 20
)

type gcodeIndex struct {
	size   int64
	starts []int64
	total  int
}

var gcodeIndexes = struct {
	sync.Mutex
	m map[string]*gcodeIndex
}{m: map[string]*gcodeIndex{}}

type gcodeChunkKey struct {
	path    string
	modNano int64
	wire    int64
	chunk   int
}

type gcodeChunkEntry struct {
	key   gcodeChunkKey
	data  []byte
	nlPos []int32
}

var gcodeChunkCache = struct {
	sync.Mutex
	bytes int64
	lru   *list.List
	m     map[gcodeChunkKey]*list.Element
}{
	lru: list.New(),
	m:   map[gcodeChunkKey]*list.Element{},
}

var gcodeJSONPool = sync.Pool{New: func() any {
	b := make([]byte, 0, 64<<10)
	return &b
}}

func getPackedChunk(p *packedFile, k int) (*gcodeChunkEntry, error) {
	if p.path == "" || p.chunk > gcodeChunkCacheMax {
		data, err := p.decodeChunk(k, nil)
		if err != nil {
			return nil, err
		}
		return buildChunkEntry(gcodeChunkKey{}, data), nil
	}
	key := gcodeChunkKey{path: p.path, modNano: p.modified.UnixNano(), wire: p.wire, chunk: k}
	gcodeChunkCache.Lock()
	if el := gcodeChunkCache.m[key]; el != nil {
		gcodeChunkCache.lru.MoveToFront(el)
		ent := el.Value.(*gcodeChunkEntry)
		gcodeChunkCache.Unlock()
		return ent, nil
	}
	gcodeChunkCache.Unlock()

	data, err := p.decodeChunk(k, nil)
	if err != nil {
		return nil, err
	}
	ent := buildChunkEntry(key, data)

	gcodeChunkCache.Lock()
	if el := gcodeChunkCache.m[key]; el != nil {
		gcodeChunkCache.lru.MoveToFront(el)
		ent = el.Value.(*gcodeChunkEntry)
		gcodeChunkCache.Unlock()
		return ent, nil
	}
	need := int64(len(ent.data))
	for gcodeChunkCache.bytes+need > gcodeChunkCacheMax && gcodeChunkCache.lru.Len() > 0 {
		back := gcodeChunkCache.lru.Back()
		old := back.Value.(*gcodeChunkEntry)
		gcodeChunkCache.bytes -= int64(len(old.data))
		delete(gcodeChunkCache.m, old.key)
		gcodeChunkCache.lru.Remove(back)
	}
	el := gcodeChunkCache.lru.PushFront(ent)
	gcodeChunkCache.m[key] = el
	gcodeChunkCache.bytes += need
	gcodeChunkCache.Unlock()
	return ent, nil
}

func buildChunkEntry(key gcodeChunkKey, data []byte) *gcodeChunkEntry {
	var nlPos []int32
	nl := 0
	for off := 0; off < len(data); {
		i := bytes.IndexByte(data[off:], '\n')
		if i < 0 {
			break
		}
		off += i + 1
		nl++
		if nl%gcodeLineStride == 0 {
			nlPos = append(nlPos, int32(off))
		}
	}
	return &gcodeChunkEntry{key: key, data: data, nlPos: nlPos}
}

func chunkLineOffset(ent *gcodeChunkEntry, skip int) int {
	if skip <= 0 {
		return 0
	}
	off := 0
	rem := skip
	if idx := skip / gcodeLineStride; idx > 0 {
		if idx > len(ent.nlPos) {
			idx = len(ent.nlPos)
		}
		off = int(ent.nlPos[idx-1])
		rem -= idx * gcodeLineStride
	}
	data := ent.data
	for rem > 0 {
		i := bytes.IndexByte(data[off:], '\n')
		if i < 0 {
			return len(data)
		}
		off += i + 1
		rem--
	}
	return off
}

func appendJSONString(dst []byte, b []byte) []byte {
	for i := range b {
		c := b[i]
		if c < 0x20 || c == '"' || c == '\\' || c == '<' || c == '>' || c == '&' || c >= 0x80 {
			quoted, _ := json.Marshal(string(b))
			return append(dst, quoted...)
		}
	}
	dst = append(dst, '"')
	dst = append(dst, b...)
	dst = append(dst, '"')
	return dst
}

func (p *packedFile) writeLinesJSON(w http.ResponseWriter, startLine, want, total int) error {
	k := sort.Search(len(p.lines)-1, func(i int) bool { return p.lines[i+1] >= startLine })
	ent, err := getPackedChunk(p, k)
	if err != nil {
		return err
	}
	off := chunkLineOffset(ent, startLine-p.lines[k])

	bp := gcodeJSONPool.Get().(*[]byte)
	out := (*bp)[:0]
	defer func() {
		if cap(out) <= 4<<20 {
			*bp = out[:0]
			gcodeJSONPool.Put(bp)
		}
	}()

	out = append(out, `{"lines":[`...)
	var carry []byte
	emitted := 0
	nChunks := len(p.starts) - 1
	for emitted < want {
		if off >= len(ent.data) {
			k++
			if k >= nChunks {
				break
			}
			ent, err = getPackedChunk(p, k)
			if err != nil {
				return err
			}
			off = 0
			continue
		}
		i := bytes.IndexByte(ent.data[off:], '\n')
		if i < 0 {
			carry = append(carry, ent.data[off:]...)
			off = len(ent.data)
			continue
		}
		var line []byte
		if len(carry) > 0 {
			carry = append(carry, ent.data[off:off+i]...)
			line = carry
		} else {
			line = ent.data[off : off+i]
		}
		if len(line) > 0 && line[len(line)-1] == '\r' {
			line = line[:len(line)-1]
		}
		if emitted > 0 {
			out = append(out, ',')
		}
		out = appendJSONString(out, line)
		carry = carry[:0]
		emitted++
		off += i + 1
	}
	if len(carry) > 0 && emitted < want {
		if carry[len(carry)-1] == '\r' {
			carry = carry[:len(carry)-1]
		}
		if emitted > 0 {
			out = append(out, ',')
		}
		out = appendJSONString(out, carry)
		emitted++
	}
	for emitted < want {
		if emitted > 0 {
			out = append(out, ',')
		}
		out = append(out, `""`...)
		emitted++
	}
	out = append(out, `],"total":`...)
	out = strconv.AppendInt(out, int64(total), 10)
	out = append(out, "}\n"...)

	w.Header().Set("Cache-Control", "public, max-age=31536000, immutable")
	w.Header().Set("Content-Type", "application/json")
	w.WriteHeader(200)
	_, err = w.Write(out)
	return err
}

func indexGcode(path string, f io.Reader, size int64) (*gcodeIndex, error) {
	gcodeIndexes.Lock()
	ix := gcodeIndexes.m[path]
	gcodeIndexes.Unlock()
	if ix != nil && ix.size == size {
		return ix, nil
	}
	ix = &gcodeIndex{size: size, starts: []int64{0}, total: 1}
	buf := make([]byte, 256<<10)
	var base int64
	for {
		n, err := f.Read(buf)
		for off := 0; ; {
			i := bytes.IndexByte(buf[off:n], '\n')
			if i < 0 {
				break
			}
			off += i + 1
			if ix.total%gcodeBlockLines == 0 {
				ix.starts = append(ix.starts, base+int64(off))
			}
			ix.total++
		}
		base += int64(n)
		if err == io.EOF {
			break
		}
		if err != nil {
			return nil, err
		}
	}
	gcodeIndexes.Lock()
	if len(gcodeIndexes.m) >= 64 {
		clear(gcodeIndexes.m)
	}
	gcodeIndexes.m[path] = ix
	gcodeIndexes.Unlock()
	return ix, nil
}

func (s *Server) gcodeLines(w http.ResponseWriter, r *http.Request) {
	j := s.job(w, r)
	if j == nil {
		return
	}
	if (j.Request.Output != "gcode" && j.Request.Output != "gcode.3mf") || j.AwaitFinished(r.Context()) != StateDone {
		fail(w, 409, "no_finished_g_code")
		return
	}
	path := j.OutputPath("gcode")
	f, err := openStored(path)
	if err != nil {
		fail(w, 410, "sliced_file_has_expired")
		return
	}
	defer f.Close()
	packed, _ := f.(*packedFile)
	var ix *gcodeIndex
	total := 0
	if packed != nil {
		total = packed.lines[len(packed.lines)-1] + 1
	} else if ix, err = indexGcode(path, f, f.Size()); err != nil {
		fail(w, 500, "gcode_lines_internal", err.Error())
		return
	} else {
		total = ix.total
	}
	k, err := strconv.Atoi(r.URL.Query().Get("block"))
	if err != nil || k < 0 || k > (total-1)/gcodeBlockLines {
		fail(w, 404, "couldnt_find_g_code")
		return
	}
	want := min(gcodeBlockLines, total-k*gcodeBlockLines)
	if packed != nil {
		if err := packed.writeLinesJSON(w, k*gcodeBlockLines, want, total); err != nil {
			fail(w, 500, "gcode_lines_internal", err.Error())
		}
		return
	}
	if _, err = f.Seek(ix.starts[k], io.SeekStart); err != nil {
		fail(w, 500, "gcode_lines_internal", err.Error())
		return
	}
	lines := make([]string, 0, want)
	sc := bufio.NewScanner(f)
	sc.Buffer(make([]byte, 64<<10), 16<<20)
	for len(lines) < cap(lines) && sc.Scan() {
		lines = append(lines, sc.Text())
	}
	for len(lines) < cap(lines) {
		lines = append(lines, "")
	}
	w.Header().Set("Cache-Control", "public, max-age=31536000, immutable")
	writeJSON(w, 200, map[string]any{"total": total, "lines": lines})
}
