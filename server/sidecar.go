package main

import (
	"bufio"
	"compress/gzip"
	"context"
	"errors"
	"fmt"
	"io"
	"log"
	"math"
	"net/http"
	"os"
	"path/filepath"
	"sync"
	"time"
)

type encodeFunc func(src io.Reader, dst io.Writer, flush func() error) error

type sidecar struct {
	path  string
	stamp time.Time
	file  *os.File
	refs  int

	mu    sync.Mutex
	size  int64
	done  bool
	err   error
	grown chan struct{}
}

var sidecars = struct {
	sync.Mutex
	live map[string]*sidecar
}{live: map[string]*sidecar{}}

func liveSidecar(path string, st storedInfo) bool {
	sidecars.Lock()
	defer sidecars.Unlock()
	s := sidecars.live[path]
	return s != nil && s.stamp.Equal(st.ModTime())
}

func openSidecar(src, path string, st storedInfo, encode encodeFunc) (*sidecar, error) {
	sidecars.Lock()
	defer sidecars.Unlock()
	if s := sidecars.live[path]; s != nil && s.stamp.Equal(st.ModTime()) {
		s.refs++
		return s, nil
	}
	if f, err := os.Open(path); err == nil {
		if c, err := f.Stat(); err == nil && !c.ModTime().Before(st.ModTime()) {
			return &sidecar{file: f, refs: 1, size: c.Size(), done: true}, nil
		}
		f.Close()
	}
	in, err := os.Open(src)
	if err != nil {
		return nil, err
	}
	tmp, err := os.CreateTemp(filepath.Dir(path), filepath.Base(path)+".*.tmp")
	if err != nil {
		in.Close()
		return nil, err
	}
	s := &sidecar{path: path, stamp: st.ModTime(), file: tmp, refs: 2, grown: make(chan struct{})}
	sidecars.live[path] = s
	go s.fill(in, encode)
	return s, nil
}

func (s *sidecar) fill(in *os.File, encode encodeFunc) {
	defer s.release()
	var err error
	defer func() {
		if p := recover(); p != nil {
			err = fmt.Errorf("encoder stopped: %v", p)
		}
		in.Close()
		if err != nil {
			log.Printf("couldn't write %s: %v", filepath.Base(s.path), err)
		}
		s.mu.Lock()
		s.done, s.err = true, err
		close(s.grown)
		s.mu.Unlock()
	}()
	err = encode(in, s, func() error { return nil })
}

func (s *sidecar) Write(b []byte) (int, error) {
	n, err := s.file.Write(b)
	s.mu.Lock()
	s.size += int64(n)
	close(s.grown)
	s.grown = make(chan struct{})
	s.mu.Unlock()
	return n, err
}

func (s *sidecar) release() {
	sidecars.Lock()
	defer sidecars.Unlock()
	if s.refs--; s.refs > 0 {
		return
	}
	s.file.Close()
	if s.path == "" {
		return
	}
	current := sidecars.live[s.path] == s
	if current {
		delete(sidecars.live, s.path)
	}
	if !current || s.err != nil || os.Rename(s.file.Name(), s.path) != nil {
		os.Remove(s.file.Name())
	}
}

func (s *sidecar) wait(ctx context.Context, past int64) (int64, bool, error) {
	for {
		s.mu.Lock()
		size, done, err, grown := s.size, s.done, s.err, s.grown
		s.mu.Unlock()
		if done || size > past {
			return size, done, err
		}
		select {
		case <-grown:
		case <-ctx.Done():
			return size, false, ctx.Err()
		}
	}
}

func (s *sidecar) whole(ctx context.Context) (*io.SectionReader, error) {
	size, _, err := s.wait(ctx, math.MaxInt64)
	return io.NewSectionReader(s.file, 0, size), err
}

func (s *sidecar) finished() bool {
	s.mu.Lock()
	defer s.mu.Unlock()
	return s.done
}

func (s *sidecar) follow(w http.ResponseWriter, r *http.Request) {
	controller := http.NewResponseController(w)
	for at := int64(0); ; {
		size, done, err := s.wait(r.Context(), at)
		if err != nil {
			if at > 0 || r.Context().Err() != nil {
				panic(http.ErrAbortHandler)
			}
			failUncached(w, "couldnt_compress_output_file", err.Error())
			return
		}
		copyOrAbort(w, io.NewSectionReader(s.file, at, size-at))
		if at = size; done {
			return
		}
		controller.Flush()
	}
}

func serveResumable(w http.ResponseWriter, r *http.Request, path string, st storedInfo, suffix, etag string, encode encodeFunc) {
	h, tag := w.Header(), fmt.Sprintf(etag, st.ModTime().UnixNano(), st.Size())
	h.Set("Cache-Control", "private, max-age=31536000, immutable")
	h.Set("ETag", tag)
	if match := r.Header.Get("If-None-Match"); match == tag || match == "*" {
		w.WriteHeader(http.StatusNotModified)
		return
	}
	s, err := openSidecar(path, path+suffix, st, encode)
	if err != nil {
		failUncached(w, "couldnt_compress_output_file", err.Error())
		return
	}
	defer s.release()
	if r.Method != http.MethodHead && r.Header.Get("Range") == "" && !s.finished() {
		h.Set("Accept-Ranges", "bytes")
		s.follow(w, r)
		return
	}
	body, err := s.whole(r.Context())
	if err != nil {
		failUncached(w, "couldnt_compress_output_file", err.Error())
		return
	}
	http.ServeContent(w, r, "", time.Time{}, body)
}

func gzipped(encode encodeFunc) encodeFunc {
	return func(src io.Reader, dst io.Writer, _ func() error) error {
		b := bufio.NewWriterSize(dst, 64<<10)
		z := gzip.NewWriter(b)
		if err := encode(src, z, func() error { return errors.Join(z.Flush(), b.Flush()) }); err != nil {
			return err
		}
		return errors.Join(z.Close(), b.Flush())
	}
}
