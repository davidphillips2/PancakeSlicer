package main

import (
	"bytes"
	"compress/flate"
	"compress/gzip"
	"crypto/sha256"
	_ "embed"
	"encoding/binary"
	"encoding/hex"
	"encoding/json"
	"fmt"
	"hash/crc32"
	"io"
	"mime"
	"net/http"
	"os"
	"path/filepath"
	"regexp"
	"runtime"
	"strconv"
	"strings"
	"sync"
	"sync/atomic"
	"time"

	"github.com/andybalholm/brotli"
)

type cachedResponse struct {
	plain, zipped []byte
	etag          string
	brotli        atomic.Pointer[[]byte]
}

var brotliSlot = make(chan struct{}, 1)

func cacheResponse(b []byte) *cachedResponse { return precompressedResponse(b, nil, nil) }

func gzippedResponse(b, gzipped []byte) *cachedResponse {
	if gzipped == nil {
		var zipped bytes.Buffer
		z := gzip.NewWriter(&zipped)
		z.Write(b)
		z.Close()
		gzipped = zipped.Bytes()
	}
	return &cachedResponse{plain: b, zipped: gzipped, etag: fmt.Sprintf(`"%x"`, sha256.Sum256(b))}
}

func precompressedResponse(b, gzipped, brotliEncoded []byte) *cachedResponse {
	c := gzippedResponse(b, gzipped)
	if brotliEncoded != nil {
		c.brotli.Store(&brotliEncoded)
		return c
	}
	select {
	case brotliSlot <- struct{}{}:
	default:
		return c
	}
	go func() {
		defer func() { <-brotliSlot }()
		level := brotli.BestCompression
		if len(b) > 1<<20 {
			level = 5
		}
		var out bytes.Buffer
		w := brotli.NewWriterLevel(&out, level)
		w.Write(b)
		w.Close()
		encoded := out.Bytes()
		c.brotli.Store(&encoded)
	}()
	return c
}
func cacheJSON(value any) (*cachedResponse, error) {
	b, err := json.Marshal(value)
	if err != nil {
		return nil, err
	}
	return cacheResponse(append(b, '\n')), nil
}

func acceptsGzip(r *http.Request) bool   { return acceptsEncoding(r, "gzip") }
func acceptsBrotli(r *http.Request) bool { return acceptsEncoding(r, "br") }

func acceptsEncoding(r *http.Request, encoding string) bool {
	wildcard := false
	for _, part := range strings.Split(r.Header.Get("Accept-Encoding"), ",") {
		fields := strings.Split(strings.TrimSpace(part), ";")
		name := strings.ToLower(strings.TrimSpace(fields[0]))
		quality := 1.0
		for _, parameter := range fields[1:] {
			key, value, ok := strings.Cut(strings.TrimSpace(parameter), "=")
			if ok && strings.EqualFold(key, "q") {
				q, err := strconv.ParseFloat(value, 64)
				if err != nil {
					quality = 0
				} else {
					quality = q
				}
			}
		}
		if name == encoding {
			return quality > 0
		}
		if name == "*" {
			wildcard = quality > 0
		}
	}
	return wildcard
}
func (c *cachedResponse) serve(w http.ResponseWriter, r *http.Request, name, contentType, policy string, modified time.Time) {
	w.Header().Set("Vary", "Accept-Encoding")
	w.Header().Set("Cache-Control", policy)
	w.Header().Set("Content-Type", contentType)
	data, etag := c.plain, c.etag
	if encoded := c.brotli.Load(); encoded != nil && acceptsBrotli(r) {
		data = *encoded
		etag = strings.TrimSuffix(etag, `"`) + `-br"`
		w.Header().Set("Content-Encoding", "br")
	} else if c.zipped != nil && acceptsGzip(r) {
		data = c.zipped
		etag = strings.TrimSuffix(etag, `"`) + `-gzip"`
		w.Header().Set("Content-Encoding", "gzip")
	}
	base := strings.TrimSuffix(c.etag, `"`)
	for _, tag := range strings.Split(r.Header.Get("If-None-Match"), ",") {
		tag = strings.TrimPrefix(strings.TrimSpace(tag), "W/")
		if tag == c.etag || tag == base+`-gzip"` || tag == base+`-br"` {
			w.Header().Set("ETag", tag)
			w.WriteHeader(http.StatusNotModified)
			return
		}
	}
	w.Header().Set("ETag", etag)
	w.Header().Set("Content-Length", strconv.Itoa(len(data)))
	http.ServeContent(w, r, name, modified, bytes.NewReader(data))
}

const catalogCache = "public, max-age=300, must-revalidate"
const jobOutputCache = "private, max-age=31536000, immutable"

func etagMatches(r *http.Request, etag string) bool {
	for _, tag := range strings.Split(r.Header.Get("If-None-Match"), ",") {
		if tag = strings.TrimSpace(tag); tag == "*" || strings.TrimPrefix(tag, "W/") == strings.TrimPrefix(etag, "W/") {
			return true
		}
	}
	return false
}

func serveStream(w http.ResponseWriter, r *http.Request, f *os.File, st os.FileInfo, policy string) {
	w.Header().Set("Vary", "Accept-Encoding")
	w.Header().Set("Cache-Control", policy)
	etag := fmt.Sprintf(`W/"%x-%x"`, st.ModTime().UnixNano(), st.Size())
	w.Header().Set("ETag", etag)
	if etagMatches(r, etag) {
		w.WriteHeader(http.StatusNotModified)
		return
	}
	if !acceptsGzip(r) {
		http.ServeContent(w, r, st.Name(), st.ModTime(), f)
		return
	}
	w.Header().Set("Content-Encoding", "gzip")
	w.Header().Set("Last-Modified", st.ModTime().UTC().Format(http.TimeFormat))
	if r.Method == http.MethodHead {
		return
	}
	z := getGzipFast(w)
	defer putGzipFast(z)
	io.Copy(z, f)
}

func serveGzipped(w http.ResponseWriter, r *http.Request, path string, st storedInfo, suffix, etag string, encode encodeFunc) {
	tag := fmt.Sprintf(etag, st.ModTime().UnixNano(), st.Size())
	h := w.Header()
	h.Set("Cache-Control", jobOutputCache)
	h.Set("ETag", tag)
	h.Set("Vary", "Accept-Encoding")
	if etagMatches(r, tag) {
		w.WriteHeader(http.StatusNotModified)
		return
	}
	s, err := openSidecar(path, path+suffix, st, gzipped(encode))
	if err != nil {
		failUncached(w, "couldnt_compress_output_file", err.Error())
		return
	}
	defer s.release()
	if acceptsGzip(r) && r.Method != http.MethodHead && !s.finished() {
		h.Set("Content-Encoding", "gzip")
		s.follow(w, r)
		return
	}
	body, err := s.whole(r.Context())
	if err != nil {
		failUncached(w, "couldnt_compress_output_file", err.Error())
		return
	}
	if acceptsGzip(r) {
		h.Set("Content-Encoding", "gzip")
		h.Set("Content-Length", fmt.Sprint(body.Size()))
		if r.Method != http.MethodHead {
			copyOrAbort(w, body)
		}
		return
	}
	z, err := gzip.NewReader(body)
	if err != nil {
		failUncached(w, "couldnt_open_output_file")
		return
	}
	if r.Method != http.MethodHead {
		copyOrAbort(w, z)
	}
}

func servePacked(w http.ResponseWriter, r *http.Request, f *packedFile) {
	tag := fmt.Sprintf(`W/"%x-%x"`, f.ModTime().UnixNano(), f.Size())
	h := w.Header()
	h.Set("Cache-Control", "private, max-age=31536000, immutable")
	h.Set("ETag", tag)
	h.Set("Vary", "Accept-Encoding")
	if match := r.Header.Get("If-None-Match"); match == tag || match == "*" {
		w.WriteHeader(http.StatusNotModified)
		return
	}
	switch {
	case acceptsBrotli(r):
		h.Set("Content-Encoding", "br")
		h.Set("Content-Length", fmt.Sprint(f.wire))
		if r.Method != http.MethodHead {
			if _, err := f.f.Seek(0, io.SeekStart); err != nil {
				panic(http.ErrAbortHandler)
			}
			copyOrAbort(w, f.f)
		}
	case acceptsGzip(r):
		h.Set("Content-Encoding", "gzip")
		if r.Method != http.MethodHead {
			if err := gzipPacked(w, f); err != nil {
				panic(http.ErrAbortHandler)
			}
		}
	default:
		h.Set("Content-Length", fmt.Sprint(f.Size()))
		if r.Method != http.MethodHead {
			copyOrAbort(w, f)
		}
	}
}

var flateLevel2Pool = sync.Pool{New: func() any {
	z, _ := flate.NewWriter(io.Discard, 2)
	return z
}}

func gf2MatrixTimes(mat *[32]uint32, vec uint32) uint32 {
	var sum uint32
	for i := 0; vec != 0; i++ {
		if vec&1 != 0 {
			sum ^= mat[i]
		}
		vec >>= 1
	}
	return sum
}

func gf2MatrixSquare(square, mat *[32]uint32) {
	for n := range 32 {
		square[n] = gf2MatrixTimes(mat, mat[n])
	}
}

func crc32Combine(crc1, crc2 uint32, len2 int64) uint32 {
	if len2 <= 0 {
		return crc1
	}
	var odd, even [32]uint32
	odd[0] = crc32.IEEE
	row := uint32(1)
	for n := 1; n < 32; n++ {
		odd[n] = row
		row <<= 1
	}
	gf2MatrixSquare(&even, &odd)
	gf2MatrixSquare(&odd, &even)
	for {
		gf2MatrixSquare(&even, &odd)
		if len2&1 != 0 {
			crc1 = gf2MatrixTimes(&even, crc1)
		}
		len2 >>= 1
		if len2 == 0 {
			break
		}
		gf2MatrixSquare(&odd, &even)
		if len2&1 != 0 {
			crc1 = gf2MatrixTimes(&odd, crc1)
		}
		len2 >>= 1
		if len2 == 0 {
			break
		}
	}
	return crc1 ^ crc2
}

func gzipPacked(w io.Writer, f *packedFile) error {
	if _, err := io.WriteString(w, "\x1f\x8b\x08\x00\x00\x00\x00\x00\x00\xff"); err != nil {
		return err
	}
	nChunks := len(f.starts) - 1
	var totalCRC uint32
	for k := range nChunks {
		totalCRC = crc32Combine(totalCRC, f.sums[k], int64(f.chunkLen(k)))
	}
	if nChunks == 1 {
		raw, err := f.decodeChunk(0, nil)
		if err != nil {
			return err
		}
		if err := gzipRawBlocks(w, raw); err != nil {
			return err
		}
	} else {
		maxInFlight := max(1, packDecodeMem/int(f.chunk))
		nWorkers := max(1, min(runtime.GOMAXPROCS(0), packWorkers, nChunks, maxInFlight))
		type slot struct {
			raw    []byte
			out    bytes.Buffer
			z      *flate.Writer
			err    error
			done   chan struct{}
			active bool
		}
		slots := make([]slot, nWorkers)
		for i := range slots {
			slots[i] = slot{z: flateLevel2Pool.Get().(*flate.Writer), done: make(chan struct{}, 1)}
		}
		defer func() {
			for i := range slots {
				if slots[i].active {
					<-slots[i].done
				}
				slots[i].z.Reset(io.Discard)
				flateLevel2Pool.Put(slots[i].z)
			}
		}()
		dispatch := func(s *slot, k int) {
			s.active = true
			go func() {
				var raw []byte
				raw, s.err = f.decodeChunk(k, s.raw)
				if s.err == nil {
					s.raw = raw
					s.out.Reset()
					s.z.Reset(&s.out)
					if _, err := s.z.Write(raw); err != nil {
						s.err = err
					} else {
						s.err = s.z.Flush()
					}
				}
				s.done <- struct{}{}
			}()
		}
		for k := range nWorkers {
			dispatch(&slots[k], k)
		}
		var firstErr error
		for k := range nChunks {
			s := &slots[k%nWorkers]
			<-s.done
			s.active = false
			if firstErr == nil {
				if s.err != nil {
					firstErr = s.err
				} else if _, err := w.Write(s.out.Bytes()); err != nil {
					firstErr = err
				}
			}
			if next := k + nWorkers; next < nChunks && firstErr == nil {
				dispatch(s, next)
			}
		}
		if firstErr != nil {
			return firstErr
		}
	}
	le := binary.LittleEndian
	_, err := w.Write(le.AppendUint32(le.AppendUint32([]byte{3, 0}, totalCRC), uint32(f.size)))
	return err
}

func gzipRawBlocks(w io.Writer, raw []byte) error {
	const blockLen = 512 << 10
	nBlocks := (len(raw) + blockLen - 1) / blockLen
	nWorkers := max(1, min(runtime.GOMAXPROCS(0), packWorkers, nBlocks))
	if nWorkers == 1 {
		z := flateLevel2Pool.Get().(*flate.Writer)
		defer func() {
			z.Reset(io.Discard)
			flateLevel2Pool.Put(z)
		}()
		z.Reset(w)
		if _, err := z.Write(raw); err != nil {
			return err
		}
		return z.Flush()
	}
	type slot struct {
		out    bytes.Buffer
		z      *flate.Writer
		err    error
		done   chan struct{}
		active bool
	}
	slots := make([]slot, nWorkers)
	for i := range slots {
		slots[i] = slot{z: flateLevel2Pool.Get().(*flate.Writer), done: make(chan struct{}, 1)}
	}
	defer func() {
		for i := range slots {
			if slots[i].active {
				<-slots[i].done
			}
			slots[i].z.Reset(io.Discard)
			flateLevel2Pool.Put(slots[i].z)
		}
	}()
	dispatch := func(s *slot, k int) {
		s.active = true
		go func() {
			from := k * blockLen
			to := min(len(raw), from+blockLen)
			s.out.Reset()
			s.z.Reset(&s.out)
			if _, err := s.z.Write(raw[from:to]); err != nil {
				s.err = err
			} else {
				s.err = s.z.Flush()
			}
			s.done <- struct{}{}
		}()
	}
	for k := range nWorkers {
		dispatch(&slots[k], k)
	}
	var firstErr error
	for k := range nBlocks {
		s := &slots[k%nWorkers]
		<-s.done
		s.active = false
		if firstErr == nil {
			if s.err != nil {
				firstErr = s.err
			} else if _, err := w.Write(s.out.Bytes()); err != nil {
				firstErr = err
			}
		}
		if next := k + nWorkers; next < nBlocks && firstErr == nil {
			dispatch(s, next)
		}
	}
	return firstErr
}

func copyOrAbort(w io.Writer, src io.Reader) {
	if _, err := io.Copy(w, src); err != nil {
		panic(http.ErrAbortHandler)
	}
}

func failUncached(w http.ResponseWriter, code string, args ...any) {
	for _, h := range []string{"Cache-Control", "ETag", "Content-Encoding", "Content-Disposition"} {
		w.Header().Del(h)
	}
	fail(w, 500, code, args...)
}

type staticEntry struct {
	modified time.Time
	size     int64
	response *cachedResponse
	build    string
	page     []byte
}
type staticCache struct {
	mu    sync.Mutex
	files map[string]staticEntry
}

var hashedAsset = regexp.MustCompile(`-[a-zA-Z0-9_-]{8,}\.[a-zA-Z0-9]+$`)

func mimeType(path string) string {
	t := mime.TypeByExtension(filepath.Ext(path))
	if t == "" {
		return "application/octet-stream"
	}
	return t
}
func (c *staticCache) serve(w http.ResponseWriter, r *http.Request, path string, st os.FileInfo, page func(*http.Request, []byte) []byte) {
	policy := "public, max-age=300, must-revalidate"
	if filepath.Base(path) == "index.html" {
		policy = "no-cache"
	} else if filepath.Base(filepath.Dir(path)) == "assets" && hashedAsset.MatchString(filepath.Base(path)) {
		policy = "public, max-age=31536000, immutable"
	}
	contentType := mimeType(path)
	if st.Size() > 8<<20 {
		f, err := os.Open(path)
		if err != nil {
			http.NotFound(w, r)
			return
		}
		defer f.Close()
		w.Header().Set("Content-Type", contentType)
		serveStream(w, r, f, st, policy)
		return
	}
	entry, ok := c.entry(path, st)
	if !ok {
		http.NotFound(w, r)
		return
	}
	if entry.page != nil && page != nil {
		if body := page(r, entry.page); body != nil {
			gzippedResponse(body, nil).serve(w, r, st.Name(), contentType, "private, no-store", time.Time{})
			return
		}
	}
	entry.response.serve(w, r, st.Name(), contentType, policy, st.ModTime())
}

func (c *staticCache) entry(path string, st os.FileInfo) (staticEntry, bool) {
	c.mu.Lock()
	defer c.mu.Unlock()
	entry, ok := c.files[path]
	if ok && entry.size == st.Size() && entry.modified.Equal(st.ModTime()) {
		return entry, true
	}
	b, err := os.ReadFile(path)
	if err != nil {
		return staticEntry{}, false
	}
	entry = staticEntry{modified: st.ModTime(), size: st.Size()}
	if filepath.Base(path) == "index.html" {
		sum := sha256.Sum256(b)
		entry.build = hex.EncodeToString(sum[:6])
		b = bytes.Replace(b, []byte("</head>"), []byte(`<meta name="orca-build" content="`+entry.build+`"></head>`), 1)
		entry.page = b
	}
	switch strings.ToLower(filepath.Ext(path)) {
	case ".png", ".webp":
		entry.response = &cachedResponse{plain: b, etag: fmt.Sprintf(`"%x"`, sha256.Sum256(b))}
	default:
		entry.response = precompressedResponse(b, sibling(path+".gz", st), sibling(path+".br", st))
	}
	c.files[path] = entry
	return entry, true
}

func sibling(path string, of os.FileInfo) []byte {
	st, err := os.Stat(path)
	if err != nil || st.ModTime().Before(of.ModTime()) {
		return nil
	}
	b, err := os.ReadFile(path)
	if err != nil {
		return nil
	}
	return b
}

func (c *staticCache) build(dir string) string {
	index := filepath.Join(dir, "index.html")
	st, err := os.Stat(index)
	if err != nil || !st.Mode().IsRegular() {
		return ""
	}
	entry, _ := c.entry(index, st)
	return entry.build
}
