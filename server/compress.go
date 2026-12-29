package main

import (
	"compress/gzip"
	"io"
	"net/http"
	"strings"
	"sync"

	"github.com/andybalholm/brotli"
)

const gzipMinBytes = 1024

var (
	gzipFastPool = sync.Pool{New: func() any {
		z, _ := gzip.NewWriterLevel(io.Discard, gzip.BestSpeed)
		return z
	}}
	brotliHTTPPool = sync.Pool{New: func() any {
		return brotli.NewWriterLevel(io.Discard, 5)
	}}
)

func getGzipFast(w io.Writer) *gzip.Writer {
	z := gzipFastPool.Get().(*gzip.Writer)
	z.Reset(w)
	return z
}

func putGzipFast(z *gzip.Writer) {
	z.Close()
	z.Reset(io.Discard)
	gzipFastPool.Put(z)
}

func getBrotliHTTP(w io.Writer) *brotli.Writer {
	z := brotliHTTPPool.Get().(*brotli.Writer)
	z.Reset(w)
	return z
}

func putBrotliHTTP(z *brotli.Writer) {
	z.Close()
	z.Reset(io.Discard)
	brotliHTTPPool.Put(z)
}

func gzipJSON(next http.Handler) http.Handler {
	return http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		switch encoding := strings.ToLower(strings.TrimSpace(r.Header.Get("Content-Encoding"))); encoding {
		case "", "identity":
		case "gzip":
			z, err := gzip.NewReader(r.Body)
			if err != nil {
				logWarn("%s %s 400: unreadable gzip request body", logPrefix(r.Method, 32), logPrefix(logRequestPath(r.URL.Path), 256))
				if _, versioned := apiPath(r.URL.Path); versioned {
					writeProblem(w, 400, newFailure("couldnt_read_compressed_request"))
				} else {
					fail(w, 400, "couldnt_read_compressed_request")
				}
				return
			}
			r.Body = struct {
				io.Reader
				io.Closer
			}{z, r.Body}
			r.Header.Del("Content-Encoding")
			r.Header.Del("Content-Length")
			r.ContentLength = -1
		default:
			logWarn("%s %s 415: request Content-Encoding %q", logPrefix(r.Method, 32), logPrefix(logRequestPath(r.URL.Path), 256), logPrefix(encoding, 64))
			if _, versioned := apiPath(r.URL.Path); versioned {
				writeProblem(w, http.StatusUnsupportedMediaType, newFailure("request_bodies_may_gzip"))
			} else {
				fail(w, http.StatusUnsupportedMediaType, "request_bodies_may_gzip")
			}
			return
		}
		encoding := ""
		if acceptsBrotli(r) {
			encoding = "br"
		} else if acceptsGzip(r) {
			encoding = "gzip"
		}
		if !strings.HasPrefix(r.URL.Path, "/api/") || encoding == "" {
			next.ServeHTTP(w, r)
			return
		}
		g := &gzipWriter{ResponseWriter: w, encoding: encoding}
		defer g.close()
		next.ServeHTTP(g, r)
	})
}

type gzipWriter struct {
	http.ResponseWriter
	status   int
	decided  bool
	plain    bool
	pending  []byte
	encoding string
	gz       *gzip.Writer
	br       *brotli.Writer
}

func (g *gzipWriter) WriteHeader(status int) {
	if g.status == 0 {
		g.status = status
	}
	h := g.Header()
	if status >= 200 && status != http.StatusNoContent && status != http.StatusNotModified && status != http.StatusPartialContent &&
		h.Get("Content-Encoding") == "" && strings.HasPrefix(h.Get("Content-Type"), "application/json") {
		return
	}
	g.decide(true)
}

func (g *gzipWriter) decide(plain bool) {
	if g.decided {
		return
	}
	g.decided, g.plain = true, plain
	if g.status == 0 {
		g.status = http.StatusOK
	}
	if !plain {
		h := g.Header()
		h.Del("Content-Length")
		h.Set("Content-Encoding", g.encoding)
		h.Add("Vary", "Accept-Encoding")
		if g.encoding == "br" {
			g.br = getBrotliHTTP(g.ResponseWriter)
		} else {
			g.gz = getGzipFast(g.ResponseWriter)
		}
	}
	g.ResponseWriter.WriteHeader(g.status)
}

func (g *gzipWriter) writeCompressed(b []byte) (int, error) {
	if g.br != nil {
		return g.br.Write(b)
	}
	return g.gz.Write(b)
}

func (g *gzipWriter) Write(b []byte) (int, error) {
	if g.status == 0 {
		g.WriteHeader(http.StatusOK)
	}
	if !g.decided {
		if len(g.pending) == 0 && len(b) >= gzipMinBytes {
			g.decide(false)
			return g.writeCompressed(b)
		}
		g.pending = append(g.pending, b...)
		if len(g.pending) < gzipMinBytes {
			return len(b), nil
		}
		g.decide(false)
		if _, err := g.writeCompressed(g.pending); err != nil {
			return 0, err
		}
		g.pending = nil
		return len(b), nil
	}
	if g.plain {
		return g.ResponseWriter.Write(b)
	}
	return g.writeCompressed(b)
}

func (g *gzipWriter) close() {
	if !g.decided && g.status != 0 {
		g.decide(true)
		g.ResponseWriter.Write(g.pending)
	}
	if g.br != nil {
		putBrotliHTTP(g.br)
		g.br = nil
	}
	if g.gz != nil {
		putGzipFast(g.gz)
		g.gz = nil
	}
}

func (g *gzipWriter) Flush() {
	if !g.decided && g.status != 0 {
		g.decide(len(g.pending) < gzipMinBytes)
		if g.plain {
			g.ResponseWriter.Write(g.pending)
		} else {
			g.writeCompressed(g.pending)
		}
		g.pending = nil
	}
	if g.br != nil {
		g.br.Flush()
	} else if g.gz != nil {
		g.gz.Flush()
	}
	http.NewResponseController(g.ResponseWriter).Flush()
}

func (g *gzipWriter) Unwrap() http.ResponseWriter { return g.ResponseWriter }

func serveAssetGzip(w http.ResponseWriter, r *http.Request, f io.ReadSeeker, size int64, sum string) bool {
	if size < 16<<10 || r.Header.Get("Range") != "" || !acceptsGzip(r) {
		return false
	}
	magic := make([]byte, 5)
	n, _ := io.ReadFull(f, magic)
	f.Seek(0, io.SeekStart)
	if m := string(magic[:n]); strings.HasPrefix(m, "PK\x03\x04") || m == "DRACO" {
		return false
	}
	etag := `"` + sum + `-gzip"`
	w.Header().Set("Vary", "Accept-Encoding")
	w.Header().Set("ETag", etag)
	for _, tag := range strings.Split(r.Header.Get("If-None-Match"), ",") {
		if t := strings.TrimPrefix(strings.TrimSpace(tag), "W/"); t == etag || t == `"`+sum+`"` || t == "*" {
			w.WriteHeader(http.StatusNotModified)
			return true
		}
	}
	w.Header().Set("Content-Encoding", "gzip")
	if r.Method == http.MethodHead {
		return true
	}
	z := getGzipFast(w)
	defer putGzipFast(z)
	io.Copy(z, f)
	return true
}
