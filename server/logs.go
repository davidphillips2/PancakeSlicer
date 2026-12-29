package main

import (
	"bytes"
	"mime"
	"net/http"
	"strconv"
	"sync"
	"time"
)

const logTailBytes = 1 << 20

type logTail struct {
	mu    sync.Mutex
	lines [][]byte
	size  int
}

var serverLog = &logTail{}

func (l *logTail) Write(p []byte) (int, error) {
	l.mu.Lock()
	defer l.mu.Unlock()
	for _, line := range bytes.SplitAfter(p, []byte{'\n'}) {
		if len(line) == 0 {
			continue
		}
		line = bytes.Clone(line)
		if line[len(line)-1] != '\n' {
			line = append(line, '\n')
		}
		l.lines = append(l.lines, line)
		l.size += len(line)
	}
	for l.size > logTailBytes && len(l.lines) > 1 {
		l.size -= len(l.lines[0])
		l.lines[0] = nil
		l.lines = l.lines[1:]
	}
	return len(p), nil
}

func (l *logTail) last(n int) []byte {
	l.mu.Lock()
	defer l.mu.Unlock()
	lines := l.lines
	if n > 0 && len(lines) > n {
		lines = lines[len(lines)-n:]
	}
	return bytes.Join(lines, nil)
}

func serveLog(w http.ResponseWriter, r *http.Request) {
	if searchLog(w, r) {
		return
	}
	n, _ := strconv.Atoi(r.URL.Query().Get("lines"))
	w.Header().Set("Content-Type", "text/plain; charset=utf-8")
	w.Header().Set("Cache-Control", "no-store")
	if r.URL.Query().Get("download") == "1" {
		name := "pancakeslicer-" + time.Now().UTC().Format("20060102-150405") + ".log"
		w.Header().Set("Content-Disposition", mime.FormatMediaType("attachment", map[string]string{"filename": name}))
	}
	w.Write(serverLog.last(n))
}
