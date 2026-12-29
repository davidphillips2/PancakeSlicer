package main

import (
	"crypto/sha256"
	"encoding/hex"
	"encoding/json"
	"errors"
	"io"
	"io/fs"
	"log"
	"net"
	"net/http"
	"os"
	"path/filepath"
	"regexp"
	"runtime"
	"sort"
	"sync"
	"syscall"
	"time"
)

type blobStore struct {
	root   string
	limit  func() int64
	mu     sync.Mutex
	assets *workspaceStore
}

var blobDigest = regexp.MustCompile(`^[0-9a-f]{64}$`)

func (b *blobStore) path(sum string) string { return filepath.Join(b.root, sum[:2], sum) }

func (b *blobStore) register(mux router, maxUpload func() int64) {
	mux.HandleFunc("PUT /api/blobs/{sha256}", func(w http.ResponseWriter, r *http.Request) { b.put(w, r, maxUpload()) })
	mux.HandleFunc("POST /api/blobs/missing", b.missing)
}

func (b *blobStore) has(sum string) bool {
	now := time.Now()
	if os.Chtimes(b.path(sum), now, now) == nil {
		return true
	}
	info, err := os.Stat(b.path(sum))
	return err == nil && info.Mode().IsRegular()
}

func renameRetry(from, to string) error {
	err := os.Rename(from, to)
	for i := 0; err != nil && runtime.GOOS == "windows" && i < 10; i++ {
		var errno syscall.Errno
		if !errors.As(err, &errno) || errno != 5 && errno != 32 && errno != 33 {
			break
		}
		time.Sleep(50 * time.Millisecond)
		err = os.Rename(from, to)
	}
	return err
}

func fileDigest(path string) (string, error) {
	f, err := os.Open(path)
	if err != nil {
		return "", err
	}
	defer f.Close()
	hash := sha256.New()
	if _, err := io.Copy(hash, f); err != nil {
		return "", err
	}
	return hex.EncodeToString(hash.Sum(nil)), nil
}

func linkOrCopy(from, to string) error {
	if runtime.GOOS != "windows" && os.Chmod(from, 0400) == nil {
		if err := os.Link(from, to); err == nil || errors.Is(err, fs.ErrExist) {
			return nil
		}
	}
	in, err := os.Open(from)
	if err != nil {
		return err
	}
	defer in.Close()
	out, err := os.CreateTemp(filepath.Dir(to), ".copy-*")
	if err != nil {
		return err
	}
	defer os.Remove(out.Name())
	_, err = io.Copy(out, in)
	if err = errors.Join(err, out.Sync(), out.Close()); err != nil {
		return err
	}
	return renameRetry(out.Name(), to)
}

func (b *blobStore) adopt(sum string) bool {
	if b.assets == nil {
		return false
	}
	path := b.assets.assetPath("sha256-" + sum)
	if digest, err := fileDigest(path); err != nil || digest != sum {
		return false
	}
	if err := os.MkdirAll(filepath.Dir(b.path(sum)), 0700); err != nil {
		return false
	}
	if err := linkOrCopy(path, b.path(sum)); err != nil {
		log.Printf("blob storage: %v", err)
		return false
	}
	go b.evict()
	return b.has(sum)
}

func missingDigests(w http.ResponseWriter, r *http.Request, has func(string) bool) {
	var body struct {
		SHA256 []string `json:"sha256"`
	}
	if json.NewDecoder(http.MaxBytesReader(w, r.Body, 1<<20)).Decode(&body) != nil || len(body.SHA256) > 4096 {
		fail(w, 400, "missing_needs_sha256_most")
		return
	}
	missing := []string{}
	for _, sum := range body.SHA256 {
		if !blobDigest.MatchString(sum) {
			fail(w, 400, "digests_must_lowercase_hex")
			return
		}
		if !has(sum) {
			missing = append(missing, sum)
		}
	}
	writeJSON(w, 200, map[string]any{"missing": missing})
}

func (b *blobStore) missing(w http.ResponseWriter, r *http.Request) {
	missingDigests(w, r, func(sum string) bool { return b.has(sum) || b.adopt(sum) })
}

func (b *blobStore) put(w http.ResponseWriter, r *http.Request, maxUpload int64) {
	sum := r.PathValue("sha256")
	if !blobDigest.MatchString(sum) {
		fail(w, 400, "blob_name_must_lowercase")
		return
	}
	if b.has(sum) {
		io.Copy(io.Discard, io.LimitReader(r.Body, 1<<20))
		writeJSON(w, 200, map[string]string{"sha256": sum})
		return
	}
	saved, err := b.save(http.MaxBytesReader(w, r.Body, maxUpload), sum)
	if err != nil {
		blobSaveFailure(w, err)
		return
	}
	writeJSON(w, 201, map[string]string{"sha256": saved})
}

var errBlobDigest = errors.New("uploaded file checksum did not match")

type blobStorageError struct {
	code string
	err  error
}

func (e *blobStorageError) Error() string { return e.err.Error() }
func (e *blobStorageError) Unwrap() error { return e.err }

func (b *blobStore) save(in io.Reader, expected string) (string, error) {
	if err := os.MkdirAll(b.root, 0700); err != nil {
		return "", &blobStorageError{"file_storage_server_isnt", err}
	}
	f, err := os.CreateTemp(b.root, ".blob-*")
	if err != nil {
		return "", &blobStorageError{"file_storage_server_isnt", err}
	}
	renamed := false
	defer func() {
		if !renamed {
			_ = os.Chmod(f.Name(), 0600)
			_ = os.Remove(f.Name())
		}
	}()
	hash := sha256.New()
	_, err = io.Copy(io.MultiWriter(f, hash), in)
	if err = errors.Join(err, f.Close()); err != nil {
		return "", err
	}
	sum := hex.EncodeToString(hash.Sum(nil))
	if expected != "" && sum != expected {
		return "", errBlobDigest
	}
	if err := os.MkdirAll(filepath.Dir(b.path(sum)), 0700); err != nil {
		return "", &blobStorageError{"file_storage_server_isnt", err}
	}
	err = os.Chmod(f.Name(), 0400)
	if err == nil {
		err = renameRetry(f.Name(), b.path(sum))
	}
	renamed = err == nil
	if err != nil && !b.has(sum) {
		return "", &blobStorageError{"server_couldnt_save_uploaded", err}
	}
	go b.evict()
	return sum, nil
}

func blobSaveFailure(w http.ResponseWriter, err error) {
	var tooLarge *http.MaxBytesError
	var timeout net.Error
	var stored *blobStorageError
	switch {
	case errors.As(err, &tooLarge):
		fail(w, 413, "file_larger_than_servers")
	case errors.As(err, &timeout) && timeout.Timeout():
		w.Header().Set("Connection", "close")
		fail(w, http.StatusRequestTimeout, "upload_took_too_long")
	case errors.As(err, &stored):
		log.Printf("blob storage: %v", stored.err)
		fail(w, storageStatus(stored.err), stored.code)
	case storageFull(err):
		fail(w, 507, "server_couldnt_save_uploaded")
	case errors.Is(err, errBlobDigest):
		fail(w, 400, "uploaded_files_checksum_didnt")
	default:
		fail(w, 400, "file_upload_interrupted_before")
	}
}

func (s *Server) uploadFile(w http.ResponseWriter, r *http.Request) {
	sum, err := s.blobs.save(http.MaxBytesReader(w, r.Body, s.cfg.live().MaxUploadSize), "")
	if err != nil {
		blobSaveFailure(w, err)
		return
	}
	writeJSON(w, 201, map[string]string{"sha256": sum})
}

func (b *blobStore) stage(sum, dst string, writable bool) error {
	src := b.path(sum)
	if !b.has(sum) {
		return fs.ErrNotExist
	}
	if !writable && os.Link(src, dst) == nil {
		return nil
	}
	in, err := os.Open(src)
	if err != nil {
		return err
	}
	defer in.Close()
	out, err := os.OpenFile(dst, os.O_CREATE|os.O_EXCL|os.O_WRONLY, 0600)
	if err != nil {
		return err
	}
	_, err = io.Copy(out, in)
	return errors.Join(err, out.Close())
}

func (b *blobStore) evict() {
	if !b.mu.TryLock() {
		return
	}
	defer b.mu.Unlock()
	type entry struct {
		path string
		size int64
		used time.Time
	}
	var entries []entry
	var total int64
	filepath.WalkDir(b.root, func(path string, d fs.DirEntry, err error) error {
		if err != nil || d.IsDir() || !blobDigest.MatchString(d.Name()) {
			return nil
		}
		if info, err := d.Info(); err == nil {
			entries = append(entries, entry{path, info.Size(), info.ModTime()})
			total += info.Size()
		}
		return nil
	})
	limit := b.limit()
	if total <= limit {
		return
	}
	sort.Slice(entries, func(i, j int) bool { return entries[i].used.Before(entries[j].used) })
	for _, e := range entries {
		if total <= limit*4/5 {
			break
		}
		if os.Remove(e.path) == nil {
			total -= e.size
		}
	}
}

func (b *blobStore) clear(grace time.Duration) error {
	b.mu.Lock()
	defer b.mu.Unlock()
	return filepath.WalkDir(b.root, func(path string, d fs.DirEntry, err error) error {
		if errors.Is(err, fs.ErrNotExist) {
			return nil
		}
		if err != nil || d.IsDir() || !blobDigest.MatchString(d.Name()) {
			return err
		}
		info, err := d.Info()
		if err != nil || time.Since(info.ModTime()) < grace {
			return nil
		}
		if err := os.Remove(path); !errors.Is(err, fs.ErrNotExist) {
			return err
		}
		return nil
	})
}
