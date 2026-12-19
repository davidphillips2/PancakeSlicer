package main

import (
	"bytes"
	"context"
	"crypto/md5"
	"encoding/hex"
	"fmt"
	"io"
	"net/http"
	"net/http/httptest"
	"net/url"
	"os"
	"path/filepath"
	"strings"
	"sync"
	"sync/atomic"
	"testing"
)

type mockCC2UploadServer struct {
	mu             sync.Mutex
	uploadAddrs    map[string]struct{}
	chunksSeen     int
	received       bytes.Buffer
	failChunk      int
	failStatus     int
	failErrorCode  int
	closeOnChunk   int
	expectedToken  string
	expectedName   string
	expectedDigest string
	expectedTotal  int64
}

func (m *mockCC2UploadServer) handler(t *testing.T) http.Handler {
	t.Helper()
	return http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		switch {
		case r.Method == http.MethodGet && r.URL.Path == "/system/info":
			if r.Header.Get("X-Token") != m.expectedToken {
				w.WriteHeader(http.StatusUnauthorized)
				return
			}
			w.Header().Set("Content-Type", "application/json")
			fmt.Fprint(w, `{"error_code":0,"system_info":{"sn":"CC2TEST001"}}`+"\n")
		case r.Method == http.MethodPut && r.URL.Path == "/upload":
			body, err := io.ReadAll(r.Body)
			if err != nil {
				t.Errorf("reading upload chunk: %v", err)
				w.WriteHeader(http.StatusInternalServerError)
				return
			}
			m.mu.Lock()
			defer m.mu.Unlock()
			m.chunksSeen++
			reqNum := m.chunksSeen
			if m.uploadAddrs == nil {
				m.uploadAddrs = make(map[string]struct{})
			}
			m.uploadAddrs[r.RemoteAddr] = struct{}{}

			// Mirror CC2 libhv/1.3.4: opening fresh TCP connections triggers HTTP 429 on chunk 4.
			if len(m.uploadAddrs) > 1 && reqNum >= 4 {
				w.Header().Set("Content-Type", "application/json")
				w.WriteHeader(http.StatusTooManyRequests)
				fmt.Fprint(w, `{"error_code":429}`+"\n")
				return
			}
			if m.failChunk == reqNum {
				w.Header().Set("Content-Type", "application/json")
				w.WriteHeader(m.failStatus)
				fmt.Fprintf(w, `{"error_code":%d}`+"\n", m.failErrorCode)
				return
			}
			if r.Header.Get("X-Token") != m.expectedToken {
				w.WriteHeader(http.StatusUnauthorized)
				return
			}
			if r.Header.Get("X-File-Name") != m.expectedName {
				t.Errorf("chunk %d X-File-Name = %q, want %q", reqNum, r.Header.Get("X-File-Name"), m.expectedName)
			}
			if r.Header.Get("X-File-MD5") != m.expectedDigest {
				t.Errorf("chunk %d X-File-MD5 = %q, want %q", reqNum, r.Header.Get("X-File-MD5"), m.expectedDigest)
			}
			if len(body) > elegooChunk {
				t.Errorf("chunk %d size %d exceeds 1 MiB CC2 limit (%d)", reqNum, len(body), elegooChunk)
			}
			start := int64(m.received.Len())
			end := start + int64(len(body)) - 1
			wantRange := fmt.Sprintf("bytes %d-%d/%d", start, end, m.expectedTotal)
			if got := r.Header.Get("Content-Range"); got != wantRange {
				t.Errorf("chunk %d Content-Range = %q, want %q", reqNum, got, wantRange)
				w.Header().Set("Content-Type", "application/json")
				fmt.Fprintf(w, `{"error_code":9004,"offset":%d}`+"\n", start)
				return
			}
			m.received.Write(body)
			if m.closeOnChunk == reqNum {
				w.Header().Set("Connection", "close")
			}
			w.Header().Set("Content-Type", "application/json")
			// Trailing newline exercises body draining in elegooReply for keep-alive reuse.
			fmt.Fprintf(w, `{"error_code":0,"offset":%d}`+"\n", end)
		default:
			w.WriteHeader(http.StatusNotFound)
		}
	})
}

func testCC2Session(t *testing.T, srv *httptest.Server, p *PrinterConfig) (*hostSession, *url.URL) {
	t.Helper()
	base, err := url.Parse(srv.URL)
	if err != nil {
		t.Fatal(err)
	}
	// Mirror hostClient(): start with DisableKeepAlives: true so tests verify sendElegooSession enables keep-alive.
	client := &http.Client{
		Transport: &http.Transport{
			DisableKeepAlives: true,
		},
	}
	return &hostSession{client: client, printer: p}, base
}

func makeTempGcode(t *testing.T, name string, size int) (*os.File, string) {
	t.Helper()
	line := []byte("G1 X120.000 Y120.000 E0.05000 F3600\n")
	buf := bytes.Repeat(line, size/len(line)+1)[:size]
	path := filepath.Join(t.TempDir(), name)
	if err := os.WriteFile(path, buf, 0o600); err != nil {
		t.Fatal(err)
	}
	f, err := os.Open(path)
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() { f.Close() })
	sum := md5.Sum(buf)
	return f, hex.EncodeToString(sum[:])
}

func TestElegooCC2ChunkedKeepAlive(t *testing.T) {
	const (
		filename = "plate3_wings.gcode"
		token    = "access-123456"
		size     = 5*elegooChunk + 256*1024 // 5.25 MiB = 6 chunks (past old 3-chunk 429 threshold)
	)
	f, digest := makeTempGcode(t, filename, size)
	mock := &mockCC2UploadServer{
		expectedToken:  token,
		expectedName:   filename,
		expectedDigest: digest,
		expectedTotal:  size,
	}
	srv := httptest.NewServer(mock.handler(t))
	defer srv.Close()

	var progress atomic.Int64
	u := &upload{
		printer: &PrinterConfig{
			Name:  "Printy McPrintface",
			Kind:  "elegoolink",
			URL:   srv.URL,
			model: "Elegoo Centauri Carbon 2",
		},
		secret:   token,
		filename: filename,
		file:     f,
		size:     size,
		progress: &progress,
	}

	h, base := testCC2Session(t, srv, u.printer)
	msg, err := sendElegooSession(context.Background(), h, base, u)
	if err != nil {
		t.Fatalf("sendElegoo failed: %v", err)
	}
	if !strings.Contains(msg, filename) {
		t.Errorf("unexpected success message: %q", msg)
	}
	if mock.chunksSeen != 6 {
		t.Errorf("chunksSeen = %d, want 6", mock.chunksSeen)
	}
	if len(mock.uploadAddrs) != 1 {
		t.Errorf("distinct upload TCP connections = %d, want 1 (keep-alive reuse)", len(mock.uploadAddrs))
	}
	gotSum := md5.Sum(mock.received.Bytes())
	if got := hex.EncodeToString(gotSum[:]); got != digest {
		t.Errorf("reassembled MD5 = %s, want %s", got, digest)
	}
	if progress.Load() != size {
		t.Errorf("progress = %d, want %d", progress.Load(), size)
	}
}

func TestElegooCC2AbortsWithoutRetryOn429(t *testing.T) {
	const (
		filename = "part.gcode"
		token    = "access-123456"
		size     = 4*elegooChunk + 128
	)
	f, digest := makeTempGcode(t, filename, size)
	mock := &mockCC2UploadServer{
		expectedToken:  token,
		expectedName:   filename,
		expectedDigest: digest,
		expectedTotal:  size,
		failChunk:      2,
		failStatus:     http.StatusTooManyRequests,
		failErrorCode:  429,
	}
	srv := httptest.NewServer(mock.handler(t))
	defer srv.Close()

	var progress atomic.Int64
	u := &upload{
		printer: &PrinterConfig{
			Name:  "Printy McPrintface",
			Kind:  "elegoolink",
			URL:   srv.URL,
			model: "Elegoo Centauri Carbon 2",
		},
		secret:   token,
		filename: filename,
		file:     f,
		size:     size,
		progress: &progress,
	}

	h, base := testCC2Session(t, srv, u.printer)
	_, err := sendElegooSession(context.Background(), h, base, u)
	if err == nil || !strings.Contains(err.Error(), "429") {
		t.Fatalf("expected HTTP 429 error, got: %v", err)
	}
	if mock.chunksSeen != 2 {
		t.Errorf("chunksSeen = %d, want 2 (must abort immediately without retrying)", mock.chunksSeen)
	}
}

func TestElegooCC2AbortsOnErrorCodeAndEarlyClose(t *testing.T) {
	const (
		filename = "part.gcode"
		token    = "access-123456"
		size     = 3*elegooChunk + 128
	)
	for _, tc := range []struct {
		name          string
		failChunk     int
		failStatus    int
		failErrorCode int
		closeOnChunk  int
		wantSubstr    string
		wantChunks    int
	}{
		{"printer error_code 9004", 2, http.StatusOK, 9004, 0, "error 9004", 2},
		{"early Connection: close", 0, 0, 0, 2, "closed the upload connection", 2},
	} {
		t.Run(tc.name, func(t *testing.T) {
			f, digest := makeTempGcode(t, filename, size)
			mock := &mockCC2UploadServer{
				expectedToken:  token,
				expectedName:   filename,
				expectedDigest: digest,
				expectedTotal:  size,
				failChunk:      tc.failChunk,
				failStatus:     tc.failStatus,
				failErrorCode:  tc.failErrorCode,
				closeOnChunk:   tc.closeOnChunk,
			}
			srv := httptest.NewServer(mock.handler(t))
			defer srv.Close()

			var progress atomic.Int64
			u := &upload{
				printer: &PrinterConfig{
					Name:  "Printy McPrintface",
					Kind:  "elegoolink",
					URL:   srv.URL,
					model: "Elegoo Centauri Carbon 2",
				},
				secret:   token,
				filename: filename,
				file:     f,
				size:     size,
				progress: &progress,
			}

			h, base := testCC2Session(t, srv, u.printer)
			_, err := sendElegooSession(context.Background(), h, base, u)
			if err == nil || !strings.Contains(err.Error(), tc.wantSubstr) {
				t.Fatalf("expected error containing %q, got: %v", tc.wantSubstr, err)
			}
			if mock.chunksSeen != tc.wantChunks {
				t.Errorf("chunksSeen = %d, want %d", mock.chunksSeen, tc.wantChunks)
			}
			if len(mock.uploadAddrs) != 1 {
				t.Errorf("distinct upload TCP connections = %d, want 1", len(mock.uploadAddrs))
			}
		})
	}
}
