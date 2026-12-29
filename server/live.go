package main

import (
	"bufio"
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"log"
	"os"
	"os/exec"
	"path/filepath"
	"strconv"
	"strings"
	"sync"
	"time"
)

const (
	liveNotServed  = 75
	liveIdle       = 5 * time.Minute
	liveCancelWait = 3 * time.Second
	liveStartWait  = 10 * time.Second
	liveMaxFrame   = 4 << 20
)

type liveFrame struct {
	Seq  uint64 `json:"seq"`
	Kind string `json:"kind"`
	Data string `json:"data"`
}

type liveTask struct {
	ID     string            `json:"id,omitempty"`
	Args   []string          `json:"args,omitempty"`
	Focus  *float64          `json:"focus,omitempty"`
	Files  map[string]string `json:"files,omitempty"`
	Cancel string            `json:"cancel,omitempty"`
}

type liveEngine struct {
	session string
	setup   string
	cmd     *exec.Cmd
	stdin   io.WriteCloser
	lines   chan liveLine
	exited  chan struct{}
	dir     string
	turn    chan struct{}
	used    time.Time
	idle    *time.Timer
}

type liveLine struct {
	stream, text string
}

type liveEngines struct {
	mu      sync.Mutex
	closed  bool
	serial  int
	engines map[string]*liveEngine
}

func (m *JobManager) liveJob(j *Job) bool {
	r, c := j.Request, m.cfg.live()
	return c.LiveEngines > 0 && r.Session != "" && (r.Live || j.speculative()) && previewableRequest(r) && r.Calib == "" && !r.Edits &&
		!r.AutoOrient && !r.Floating && !r.Stiffness && !r.LowMemory && !c.LowMemory && !r.SupportFins &&
		(r.Plate || len(r.Files) == 1 && !strings.EqualFold(filepath.Ext(r.Files[0]), ".3mf")) && engineOffers(m.cfg.Tool, "--serve")
}

func (m *JobManager) liveSetup() string {
	c := m.cfg.live()
	info, err := os.Stat(m.cfg.Tool)
	if err != nil {
		return ""
	}
	return fmt.Sprint(info.Size(), info.ModTime().UnixNano(), c.SliceThreads, c.JobMemoryMB)
}

func (m *JobManager) liveEngine(session string) (*liveEngine, error) {
	setup := m.liveSetup()
	pool := &m.warm
	pool.mu.Lock()
	defer pool.mu.Unlock()
	if pool.closed {
		return nil, errors.New("service is shutting down")
	}
	if e := pool.engines[session]; e != nil {
		if e.setup == setup && !e.stopped() {
			e.used = time.Now()
			return e, nil
		}
		delete(pool.engines, session)
		go e.stop()
	}
	for len(pool.engines) >= max(1, m.cfg.live().LiveEngines) {
		var oldest *liveEngine
		for _, e := range pool.engines {
			if len(e.turn) == 1 && (oldest == nil || e.used.Before(oldest.used)) {
				oldest = e
			}
		}
		if oldest == nil {
			return nil, errors.New("every warm engine is busy")
		}
		delete(pool.engines, oldest.session)
		go oldest.stop()
	}
	pool.serial++
	e := &liveEngine{session: session, setup: setup, lines: make(chan liveLine, 256), exited: make(chan struct{}), turn: make(chan struct{}, 1),
		dir: filepath.Join(m.cfg.JobRoot, "live", strconv.Itoa(os.Getpid())+"-"+strconv.Itoa(pool.serial)), used: time.Now()}
	if err := e.start(m); err != nil {
		os.RemoveAll(e.dir)
		return nil, err
	}
	e.turn <- struct{}{}
	if pool.engines == nil {
		pool.engines = map[string]*liveEngine{}
	}
	pool.engines[session] = e
	return e, nil
}

func (e *liveEngine) start(m *JobManager) error {
	if err := os.MkdirAll(e.dir, 0700); err != nil {
		return err
	}
	cmd := exec.Command(m.cfg.Tool, "--serve")
	cmd.Dir = e.dir
	cmd.Env = engineEnv(e.dir)
	if err := m.cfg.limitJobMemory(cmd); err != nil {
		return err
	}
	configureLiveProcess(cmd)
	stdin, err := cmd.StdinPipe()
	if err != nil {
		return err
	}
	stdout, err := cmd.StdoutPipe()
	if err != nil {
		return err
	}
	stderr, err := cmd.StderrPipe()
	if err != nil {
		return err
	}
	if err := withThreads(m.cfg.live().SliceThreads, cmd.Start); err != nil {
		return err
	}
	e.cmd, e.stdin = cmd, stdin
	var readers sync.WaitGroup
	readers.Add(2)
	read := func(stream string, r io.Reader) {
		defer readers.Done()
		s := bufio.NewScanner(r)
		s.Buffer(make([]byte, 64<<10), 8<<20)
		for s.Scan() {
			e.lines <- liveLine{stream, s.Text()}
		}
		if err := s.Err(); err != nil {
			log.Printf("warm engine %s scanner error: %v", stream, err)
			if e.cmd.Cancel != nil {
				e.cmd.Cancel()
			} else if e.cmd.Process != nil {
				e.cmd.Process.Kill()
			}
		}
		io.Copy(io.Discard, r)
	}
	go read("stdout", stdout)
	go read("stderr", stderr)
	go func() {
		readers.Wait()
		cmd.Wait()
		close(e.exited)
		os.RemoveAll(e.dir)
	}()
	timeout := time.After(liveStartWait)
	for {
		select {
		case l := <-e.lines:
			if l.stream == "stdout" && l.text == "live_ready" {
				return nil
			}
		case <-e.exited:
			return errors.New("the warm engine stopped while starting")
		case <-timeout:
			e.kill()
			return errors.New("the warm engine did not start")
		}
	}
}

func (e *liveEngine) stopped() bool {
	select {
	case <-e.exited:
		return true
	default:
		return false
	}
}

func (e *liveEngine) kill() {
	if e.cmd.Cancel != nil {
		e.cmd.Cancel()
	} else {
		e.cmd.Process.Kill()
	}
	go e.drain()
}

func (e *liveEngine) drain() {
	for {
		select {
		case <-e.lines:
		case <-e.exited:
			return
		}
	}
}

func (e *liveEngine) stop() {
	e.stdin.Close()
	go e.drain()
	select {
	case <-e.exited:
	case <-time.After(liveCancelWait):
		e.kill()
		<-e.exited
	}
}

func (m *JobManager) dropLive(e *liveEngine) {
	m.warm.mu.Lock()
	if m.warm.engines[e.session] == e {
		delete(m.warm.engines, e.session)
	}
	m.warm.mu.Unlock()
}

func (m *JobManager) closeLive() {
	m.warm.mu.Lock()
	m.warm.closed = true
	engines := m.warm.engines
	m.warm.engines = nil
	m.warm.mu.Unlock()
	var stopping sync.WaitGroup
	for _, e := range engines {
		stopping.Add(1)
		go func() { defer stopping.Done(); e.stop() }()
	}
	stopping.Wait()
}

func (m *JobManager) rest(e *liveEngine) {
	if limit := m.cfg.live().LiveMemoryMB; limit > 0 && processMemory(e.cmd.Process.Pid) > int64(limit)<<20 {
		log.Printf("warm engine used more than %d MB; stopping it", limit)
		m.dropLive(e)
		go e.stop()
	}
	m.warm.mu.Lock()
	e.used = time.Now()
	if e.idle != nil {
		e.idle.Stop()
	}
	e.idle = time.AfterFunc(liveIdle, func() {
		select {
		case <-e.turn:
		default:
			return
		}
		m.dropLive(e)
		e.stop()
	})
	m.warm.mu.Unlock()
	e.turn <- struct{}{}
}

func (m *JobManager) runLive(ctx context.Context, j *Job, args []string, line func(stream, text string)) (code int, served bool) {
	e, err := m.liveEngine(j.Request.Session)
	if err != nil {
		log.Printf("job %s without a warm engine: %v", j.ID, err)
		return 0, false
	}
	select {
	case <-e.turn:
	case <-e.exited:
		m.dropLive(e)
		return 0, false
	case <-ctx.Done():
		return -1, true
	}
	send := func(r liveTask) error {
		b, err := json.Marshal(r)
		if err != nil {
			return err
		}
		_, err = e.stdin.Write(append(b, '\n'))
		return err
	}
	if err := send(liveTask{ID: j.ID, Args: args, Focus: j.Request.Focus, Files: j.inputs}); err != nil {
		m.dropLive(e)
		e.kill()
		return 0, false
	}
	ending := map[string]bool{}
	canceled, deadline := ctx.Done(), (<-chan time.Time)(nil)
	for !ending["stdout"] || !ending["stderr"] {
		select {
		case l := <-e.lines:
			if done, ok := strings.CutPrefix(l.text, "live_done "+j.ID); ok {
				ending[l.stream] = true
				if n, err := strconv.Atoi(strings.TrimSpace(done)); err == nil {
					code = n
				}
			} else if frame, ok := strings.CutPrefix(l.text, "live_frame "); ok {
				if kind, data, ok := strings.Cut(frame, " "); ok && len(data) <= liveMaxFrame {
					j.showFrame(kind, data)
				}
			} else {
				line(l.stream, l.text)
			}
		case <-canceled:
			canceled, deadline = nil, time.After(liveCancelWait)
			send(liveTask{Cancel: j.ID})
		case <-deadline:
			m.dropLive(e)
			e.kill()
			return -1, true
		case <-e.exited:
			m.dropLive(e)
			if ctx.Err() != nil {
				return -1, true
			}
			log.Printf("job %s: the warm engine stopped; slicing again in a new one", j.ID)
			return 0, false
		}
	}
	m.rest(e)
	if ctx.Err() != nil {
		return -1, true
	}
	if code == liveNotServed {
		return 0, false
	}
	return code, true
}

func (j *Job) showFrame(kind, data string) {
	j.mu.Lock()
	defer j.mu.Unlock()
	j.frameSeq++
	j.frame = &liveFrame{Seq: j.frameSeq, Kind: kind, Data: data}
	j.notifyLocked()
}

func (j *Job) frameAfter(seq uint64) *liveFrame {
	j.mu.Lock()
	defer j.mu.Unlock()
	if j.frame == nil || j.frame.Seq <= seq {
		return nil
	}
	return j.frame
}
