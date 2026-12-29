package main

import (
	"bufio"
	"bytes"
	"context"
	"crypto/rand"
	"crypto/sha256"
	"encoding/hex"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"log"
	"math"
	"os"
	"os/exec"
	"path/filepath"
	"regexp"
	"strconv"
	"strings"
	"sync"
	"syscall"
	"time"

	"github.com/OrcaSlicer/OrcaSlicer/server/resolve"
)

type JobRequest struct {
	IgnoredSettings        []string         `json:"ignored_settings,omitempty"`
	AutoOrient             bool             `json:"auto_orient,omitempty"`
	LowMemory              bool             `json:"low_memory,omitempty"`
	Library                *resolve.Request `json:"library,omitempty"`
	Submission             *submittedConfig `json:"submission,omitempty"`
	SourcePlates           []projectPlate   `json:"source_plates,omitempty"`
	PlateIndex             int              `json:"plate_index,omitempty"`
	Orient                 bool             `json:"orient,omitempty"`
	OrientScores           bool             `json:"orient_scores,omitempty"`
	Arrange                bool             `json:"arrange,omitempty"`
	ArrangeSpacing         float64          `json:"arrange_spacing,omitempty"`
	ArrangeNoRotation      bool             `json:"arrange_no_rotation,omitempty"`
	ArrangeMaterials       string           `json:"arrange_materials,omitempty"`
	WipeTower              bool             `json:"wipe_tower,omitempty"`
	Explode                bool             `json:"explode,omitempty"`
	AllowMixedTemperatures bool             `json:"allow_mixed_temperatures,omitempty"`
	Cut                    string           `json:"cut,omitempty"`
	CutKeep                string           `json:"cut_keep,omitempty"`
	CutPlaceLower          bool             `json:"cut_place_lower,omitempty"`
	CutConnectors          string           `json:"cut_connectors,omitempty"`
	CutDovetail            string           `json:"cut_dovetail,omitempty"`
	MeshOp                 string           `json:"mesh_op,omitempty"`
	SupportFins            bool             `json:"support_fins,omitempty"`
	SupportFinsNozzle      float64          `json:"support_fins_nozzle,omitempty"`
	SupportFinsLayer       float64          `json:"support_fins_layer_height,omitempty"`
	SimplifyRatio          float64          `json:"simplify_ratio,omitempty"`
	SimplifyTriangles      int              `json:"simplify_triangles,omitempty"`
	SimplifyMaxError       float64          `json:"simplify_max_error,omitempty"`
	BooleanOp              string           `json:"boolean_op,omitempty"`
	Text                   []string         `json:"text,omitempty"`
	TextSurface            []string         `json:"text_surface,omitempty"`
	ExportFormat           string           `json:"export_format,omitempty"`
	DracoBits              int              `json:"draco_bits,omitempty"`
	StepLinearDeflection   float64          `json:"step_linear_deflection,omitempty"`
	StepAngleDeflection    float64          `json:"step_angle_deflection,omitempty"`
	StepSplitCompound      bool             `json:"step_split_compound,omitempty"`
	Printer                string           `json:"printer"`
	Process                string           `json:"process"`
	Filaments              []string         `json:"filaments"`
	Overrides              [][2]string      `json:"overrides"`
	Events                 []string         `json:"events"`
	Files                  []string         `json:"files"`
	Plate                  bool             `json:"plate"`
	Output                 string           `json:"output"`
	Filename               string           `json:"filename,omitempty"`
	ProjectSettings        [][2]string      `json:"project_settings,omitempty"`
	ForcePlanar            bool             `json:"force_planar,omitempty"`
	Floating               bool             `json:"floating,omitempty"`
	Stiffness              bool             `json:"stiffness,omitempty"`
	Calib                  string           `json:"calib,omitempty"`
	CalibParams            string           `json:"calib_params,omitempty"`
	CalibHead              string           `json:"calib_head,omitempty"`
	Edits                  bool             `json:"edits,omitempty"`
	Priority               string           `json:"priority,omitempty"`
	Session                string           `json:"session,omitempty"`
	SliceGroup             string           `json:"slice_group,omitempty"`
	PreviewBudget          float64          `json:"preview_budget,omitempty"`
	Live                   bool             `json:"live,omitempty"`
	Focus                  *float64         `json:"focus,omitempty"`
}

type Event struct {
	Seq            uint64   `json:"seq"`
	QueuePosition  *int     `json:"queue_position,omitempty"`
	ETA            *float64 `json:"eta_seconds,omitempty"`
	ReplayGap      bool     `json:"replay_gap,omitempty"`
	ID             int      `json:"id"`
	Type           string   `json:"type"`
	Stream         string   `json:"stream,omitempty"`
	Line           string   `json:"line,omitempty"`
	State          JobState `json:"state,omitempty"`
	LifecycleState JobState `json:"lifecycle_state,omitempty"`
	Error          string   `json:"error,omitempty"`
	ErrorCode      string   `json:"error_code,omitempty"`
	Stage          string   `json:"stage,omitempty"`
	Pct            *float64 `json:"pct,omitempty"`
}

const maxEvents = 20000
const maxEventBytes = 8 << 20

type Job struct {
	ID             string
	Client         string
	Owner          string
	Dir            string
	Request        JobRequest
	IdempotencyKey string
	RetryOf        string
	Created        time.Time
	background     bool

	nextEvent      int
	queuePosition  int
	eta            *float64
	stageStarted   time.Time
	stageDurations map[string]float64
	stageHistory   *stageHistory
	persistenceErr error

	clearanceOnce sync.Once
	clearance     clearanceVerdict

	objectsOnce sync.Once
	objects     []PrintObject

	printMu sync.Mutex
	print   *printRecord

	inputs  map[string]string
	movesMu sync.Mutex

	mu            sync.Mutex
	frame         *liveFrame
	frameSeq      uint64
	transitions   []JobTransition
	transitionSeq uint64
	state         JobState
	started       time.Time
	finished      time.Time
	errMsg        string
	errCode       string
	failCode      string
	exitCode      *int
	slice         json.RawMessage
	events        []Event
	dropped       int
	eventBytes    int
	changed       chan struct{}
	cancel        context.CancelFunc
	stopReason    string
	stage         string
	progress      *float64
	send          *Transfer
	resultReady   bool
	claimed       bool
	watchers      int
}

type JobView struct {
	ID             string          `json:"id"`
	Stage          string          `json:"stage,omitempty"`
	Progress       *float64        `json:"progress,omitempty"`
	State          JobState        `json:"state"`
	LifecycleState JobState        `json:"lifecycle_state"`
	Created        time.Time       `json:"created"`
	Started        *time.Time      `json:"started,omitempty"`
	Finished       *time.Time      `json:"finished,omitempty"`
	Error          string          `json:"error,omitempty"`
	ErrorCode      string          `json:"error_code,omitempty"`
	ExitCode       *int            `json:"exit_code,omitempty"`
	Request        JobRequest      `json:"request"`
	DownloadURL    string          `json:"download_url,omitempty"`
	EventsURL      string          `json:"events_url"`
	Slice          json.RawMessage `json:"record,omitempty" doc:"The engine's full record. stiffness is in it when the slice asked for it"`
	Filename       string          `json:"filename,omitempty"`
	RetryOf        string          `json:"retry_of,omitempty"`
	QueuePosition  int             `json:"queue_position"`
	ETA            *float64        `json:"eta_seconds,omitempty"`
	ResultReady    bool            `json:"result_ready,omitempty"`
	HasSurfaceGrid bool            `json:"has_surface_grid"`
}

func (j *Job) View() JobView {
	v := j.snapshotView()
	v.Request.Session = ""
	var record map[string]json.RawMessage
	if bytes.Contains(v.Slice, []byte(`"surface_grid"`)) && json.Unmarshal(v.Slice, &record) == nil && record["surface_grid"] != nil {
		delete(record, "surface_grid")
		v.Slice, _ = json.Marshal(record)
		v.HasSurfaceGrid = true
	}
	return v
}

func (j *Job) snapshotView() JobView {
	j.mu.Lock()
	defer j.mu.Unlock()
	v := JobView{ID: j.ID, RetryOf: j.RetryOf, State: j.state.legacy(), LifecycleState: j.state, Created: j.Created, Error: j.errMsg, ErrorCode: j.errCode, ExitCode: j.exitCode,
		Stage: j.stage, Progress: j.progress, Request: j.Request, QueuePosition: j.queuePosition, ETA: j.eta, EventsURL: "/api/jobs/" + j.ID + "/events", Slice: j.slice,
		ResultReady: j.resultReady && !j.state.Finished()}
	if !j.started.IsZero() {
		t := j.started
		v.Started = &t
	}
	if !j.finished.IsZero() {
		t := j.finished
		v.Finished = &t
	}
	if j.state == StateDone && !j.Request.Orient && !j.Request.SupportFins && !overlayOutput(j.Request.Output) {
		v.DownloadURL = "/api/jobs/" + j.ID + "/download"
		v.Filename = j.DownloadName()
	}
	return v
}

func (j *Job) Record() json.RawMessage {
	j.mu.Lock()
	defer j.mu.Unlock()
	return j.slice
}

func (j *Job) State() JobState {
	j.mu.Lock()
	defer j.mu.Unlock()
	return j.state
}

func (j *Job) Previewable() bool {
	j.mu.Lock()
	defer j.mu.Unlock()
	return j.state == StateDone || j.resultReady && !j.state.Finished()
}

func (j *Job) AwaitFinished(ctx context.Context) JobState {
	for {
		j.mu.Lock()
		state, ready, changed := j.state, j.resultReady, j.changed
		j.mu.Unlock()
		if state.Finished() || !ready {
			return state
		}
		select {
		case <-changed:
		case <-ctx.Done():
			return state
		}
	}
}

func (j *Job) notifyLocked() {
	close(j.changed)
	j.changed = make(chan struct{})
}

func (j *Job) appendLocked(e Event) {
	j.nextEvent++
	e.ID, e.Seq = j.nextEvent, uint64(j.nextEvent)
	if len(e.Line) > maxEventBytes {
		e.Line = e.Line[:maxEventBytes]
	}
	j.eventBytes += len(e.Line)
	j.events = append(j.events, e)
	trimmed := false
	for len(j.events) > maxEvents || j.eventBytes > maxEventBytes {
		j.eventBytes -= len(j.events[0].Line)
		j.events = j.events[1:]
		j.dropped++
		trimmed = true
	}
	j.writeEventLocked(e, trimmed && j.nextEvent%1024 == 0)
	j.notifyLocked()
}

func (j *Job) log(stream, line string) {
	j.mu.Lock()
	defer j.mu.Unlock()
	e := Event{Type: "log", Stream: stream, Line: line}
	fields := strings.Fields(line)
	if (stream == "stdout" || stream == "server") && len(fields) == 3 && fields[0] == "progress" && len(fields[1]) <= 64 {
		if pct, err := strconv.ParseFloat(fields[2], 64); err == nil && pct >= 0 && pct <= 100 && !math.IsNaN(pct) && !math.IsInf(pct, 0) {
			e.Type = "progress"
			e.Stage = fields[1]
			e.Pct = &pct
			j.progressLocked(&e)
		}
	}
	j.appendLocked(e)
	if e.Type == "progress" {
		j.persistLocked()
	}
}

func (j *Job) EventsSince(after int) ([]Event, <-chan struct{}, bool) {
	j.mu.Lock()
	defer j.mu.Unlock()
	var out []Event
	if len(j.events) > 0 && after < j.events[0].ID-1 {
		id := j.events[0].ID - 1
		pos := j.queuePosition
		out = append(out, Event{ID: id, Seq: uint64(id), Type: "reset", ReplayGap: true,
			State: j.state.legacy(), LifecycleState: j.state, Stage: j.stage, Pct: j.progress,
			ETA: j.eta, QueuePosition: &pos})
	}
	for _, e := range j.events {
		if e.ID > after {
			out = append(out, e)
		}
	}
	return out, j.changed, j.state.Finished()
}

func (j *Job) OutputPath(kind string) string {
	return filepath.Join(j.Dir, "out", outputBase(j.Request)+"."+kind)
}

func (j *Job) SettingsPath() string { return filepath.Join(j.Dir, "settings.json") }

func (j *Job) writeSettings() error {
	if len(j.Request.Overrides) == 0 {
		return nil
	}
	raw, err := json.Marshal(j.Request.Overrides)
	if err != nil {
		return err
	}
	return os.WriteFile(j.SettingsPath(), raw, 0600)
}

func keyArgs(j *Job, args []string) []string {
	out := make([]string, 0, len(args)+2*len(j.Request.Overrides))
	for i := 0; i < len(args); i++ {
		if args[i] == "--stage-cache-max-mb" {
			i++
			continue
		}
		if args[i] == "--set-file" && i+1 < len(args) {
			for _, kv := range j.Request.Overrides {
				out = append(out, "--set", kv[0]+"="+kv[1])
			}
			i++
			continue
		}
		out = append(out, args[i])
	}
	return out
}

func validPiece(side string) bool {
	if side == "upper" || side == "lower" {
		return true
	}
	n, err := strconv.Atoi(strings.TrimPrefix(side, "dowel-"))
	return strings.HasPrefix(side, "dowel-") && err == nil && n > 0 && strconv.Itoa(n) == side[len("dowel-"):]
}

func (j *Job) PiecePath(side string) string {
	return filepath.Join(j.Dir, "out", outputBase(j.Request)+"."+side+".stl")
}

func (j *Job) MovesPath() string { return filepath.Join(j.Dir, "moves.bin") }

func (j *Job) plainMoves() error {
	j.movesMu.Lock()
	defer j.movesMu.Unlock()
	if _, err := os.Stat(j.MovesPath()); err == nil {
		return nil
	}
	return stripExtendedMoves(j.ExtendedMovesPath(), j.MovesPath())
}

func (j *Job) ExplodedDir() string { return filepath.Join(j.Dir, "exploded") }

func (j *Job) ExtendedMovesPath() string { return filepath.Join(j.Dir, "moves-extended.bin") }

func (j *Job) DownloadName() string {
	return j.DownloadNameFor(j.Request.Output)
}

func (j *Job) DownloadNameFor(output string) string {
	name := j.Request.Filename
	if name == "" && len(j.Request.Files) > 0 {
		name = j.Request.Files[0]
	}
	for _, ext := range []string{".gcode.3mf", ".gcode", ".3mf", ".stl", ".obj"} {
		if strings.HasSuffix(strings.ToLower(name), ext) {
			name = name[:len(name)-len(ext)]
			break
		}
	}
	if name == "" {
		name = "plate_1"
	}
	return name + "." + output
}

func meshExt(r JobRequest) string {
	switch {
	case r.MeshOp == "export" && r.ExportFormat == "drc":
		return "drc"
	case r.MeshOp == "export":
		return "3mf"
	}
	return "stl"
}

func outputBase(r JobRequest) string {
	if r.Plate || len(r.Files) == 0 {
		return "plate_1"
	}
	name := r.Files[0]
	for _, ext := range []string{".3mf", ".stl", ".obj", ".step", ".stp", ".amf"} {
		if strings.HasSuffix(strings.ToLower(name), ext) {
			return name[:len(name)-len(ext)]
		}
	}
	return name
}

type JobManager struct {
	served        map[string]uint64
	serveSeq      uint64
	cfg           Config
	pending       []*queuedJob
	active        int
	stages        *stageHistory
	warm          liveEngines
	wg            sync.WaitGroup
	mu            sync.Mutex
	jobs          map[string]*Job
	expired       map[string]time.Time
	idempotency   map[string]*idempotencyEntry
	stop          chan struct{}
	reaped        chan struct{}
	retuned       chan struct{}
	closing       bool
	uploads       map[string]*Job
	buckets       map[string]tokenBucket
	durations     [8]uint64
	durationCount uint64
	durationSum   float64
	submitted     uint64
	completedJobs [3]uint64
	rejects       [200]uint64
	responseBytes uint64
	downloadBytes uint64
}

var jobIDPattern = regexp.MustCompile(`^[0-9a-f]{32}$`)

func NewJobManager(cfg Config) (*JobManager, error) {
	if err := os.MkdirAll(cfg.JobRoot, 0o755); err != nil {
		return nil, err
	}
	if cfg.MaxJobs < 1 {
		cfg.MaxJobs = 1
	}
	if cfg.NativeHealth == nil {
		cfg.NativeHealth = newEngineHealth(cfg)
	}
	m := &JobManager{cfg: cfg, jobs: map[string]*Job{}, expired: map[string]time.Time{}, idempotency: map[string]*idempotencyEntry{}, stop: make(chan struct{}), reaped: make(chan struct{}), retuned: make(chan struct{}, 1), uploads: map[string]*Job{}, buckets: map[string]tokenBucket{}, stages: &stageHistory{durations: map[string]float64{}}}
	if err := m.restoreJobs(); err != nil {
		return nil, err
	}
	m.mu.Lock()
	m.dispatchLocked()
	m.mu.Unlock()
	go m.reap()
	go warmJobResults(m)
	cfg.Live.onChange(m.retune)
	return m, nil
}

func (m *JobManager) retune(before, after *Config) {
	m.mu.Lock()
	m.dispatchLocked()
	m.mu.Unlock()
	if before.ResultCacheMB != after.ResultCacheMB {
		m.resizeResults(after.ResultCacheMB)
	}
	select {
	case m.retuned <- struct{}{}:
	default:
	}
}

func (m *JobManager) NewJob(client string, background bool) (*Job, error) {
	m.mu.Lock()
	defer m.mu.Unlock()
	return m.newJobLocked(client, background)
}

func (m *JobManager) newJobLocked(client string, background bool) (*Job, error) {
	if err := m.admitLocked(client, background); err != nil {
		return nil, err
	}

	var b [16]byte
	if _, err := rand.Read(b[:]); err != nil {
		return nil, err
	}
	id := hex.EncodeToString(b[:])
	dir := filepath.Join(m.cfg.JobRoot, id)
	for _, sub := range []string{"input", "out", "datadir", "tmp"} {
		if err := os.MkdirAll(filepath.Join(dir, sub), 0o755); err != nil {
			return nil, errors.Join(err, os.RemoveAll(dir))
		}
	}
	j := &Job{ID: id, Client: client, Dir: dir, Created: time.Now(), background: background, state: StateIdle, changed: make(chan struct{}), stageHistory: m.stages, stageDurations: map[string]float64{}}
	m.uploads[id] = j
	return j, nil
}

func (m *JobManager) Start(j *Job) error {
	m.mu.Lock()
	defer m.mu.Unlock()
	if m.jobs[j.ID] == j {
		return nil
	}
	if m.closing {
		return &admissionError{503, "service is shutting down", 1}
	}
	if err := m.quotaLocked(); err != nil {
		return err
	}
	ctx, cancel := context.WithCancel(context.Background())
	j.mu.Lock()
	j.cancel = cancel
	j.queuePosition = 0
	j.setStateLocked(StateQueued, "")
	err := j.persistenceErr
	j.mu.Unlock()
	if err != nil {
		cancel()
		return fmt.Errorf("persist job: %w", err)
	}
	delete(m.uploads, j.ID)
	m.jobs[j.ID] = j
	m.pending = append(m.pending, &queuedJob{job: j, ctx: ctx, cancel: cancel})
	if m.cfg.Metrics {
		m.submitted++
	}
	superseded := m.retireSpeculativeLocked(j)
	if g := j.Request.SliceGroup; g != "" && !batchJob(j) {
		for _, o := range m.jobs {
			if o != j && o.Request.SliceGroup == g && o.Request.Session == j.Request.Session && !batchJob(o) {
				if _, queued := m.cancelLocked(o, "superseded"); queued {
					superseded = append(superseded, o)
				}
			}
		}
	}
	m.dispatchLocked()
	m.expectWatcher(j)
	if len(superseded) > 0 {
		go func() {
			for _, o := range superseded {
				m.completed(o)
			}
		}()
	}
	return nil
}

func (m *JobManager) Get(id string) *Job {
	m.mu.Lock()
	defer m.mu.Unlock()
	return m.jobs[id]
}

func (m *JobManager) Expired(id string) bool {
	m.mu.Lock()
	defer m.mu.Unlock()
	return time.Now().Before(m.expired[id])
}

func (m *JobManager) Cancel(j *Job) bool {
	m.mu.Lock()
	ok, queued := m.cancelLocked(j, "cancelled")
	if queued {
		m.dispatchLocked()
	}
	m.mu.Unlock()
	if queued {
		m.completed(j)
	}
	return ok
}

func (m *JobManager) cancelLocked(j *Job, reason string) (ok, queued bool) {
	j.mu.Lock()
	if j.state.Finished() || j.state == StateCanceling {
		j.mu.Unlock()
		return false, false
	}
	queued = j.state == StateQueued
	j.stopReason = reason
	j.setStateLocked(StateCanceling, j.stopReason)
	if j.cancel != nil {
		j.cancel()
	}
	if queued {
		j.setStateLocked(StateCancelled, j.stopReason)
	}
	j.mu.Unlock()
	if queued {
		for i, q := range m.pending {
			if q.job == j {
				m.pending = append(m.pending[:i], m.pending[i+1:]...)
				break
			}
		}
	}
	return true, queued
}

func (m *JobManager) Remove(j *Job) error {
	m.mu.Lock()
	defer m.mu.Unlock()
	return m.removeLocked(j)
}

func (m *JobManager) removeLocked(j *Job) error {
	if err := os.RemoveAll(j.Dir); err != nil {
		return err
	}
	delete(m.jobs, j.ID)
	if e := m.idempotency[j.IdempotencyKey]; e != nil && e.job == j {
		delete(m.idempotency, j.IdempotencyKey)
	}
	return nil
}

func (m *JobManager) Counts() (queued, running int) {
	m.mu.Lock()
	defer m.mu.Unlock()
	for _, j := range m.jobs {
		switch j.State() {
		case StateQueued:
			queued++
		case StatePreparing, StateSlicing, StateStoring, StateCanceling:
			running++
		}
	}
	return
}

func (m *JobManager) Shutdown() {
	m.mu.Lock()
	if m.closing {
		m.mu.Unlock()
		<-m.reaped
		m.wg.Wait()
		return
	}
	m.closing = true
	close(m.stop)
	for _, j := range m.jobs {
		j.mu.Lock()
		if !j.state.Finished() && j.state != StateQueued {
			j.stopReason = "server shutting down"
			if j.cancel != nil {
				j.cancel()
			}
		}
		j.mu.Unlock()
	}
	for _, q := range m.pending {
		q.cancel()
	}
	m.pending = nil
	m.mu.Unlock()
	<-m.reaped
	m.wg.Wait()
	m.closeLive()
}

func (m *JobManager) Cleanup() {}

func (m *JobManager) reap() {
	defer close(m.reaped)
	interval := func() time.Duration {
		if m.cfg.live().DiskQuota > 0 {
			return 5 * time.Second
		}
		return time.Minute
	}
	t := time.NewTicker(interval())
	defer t.Stop()
	for {
		select {
		case <-m.stop:
			return
		case <-m.retuned:
			t.Reset(interval())
			m.expire(time.Now())
		case now := <-t.C:
			m.expire(now)
		}
	}
}

func (m *JobManager) expire(now time.Time) {
	baseTTL := m.cfg.live().JobTTL
	m.mu.Lock()
	if err := m.quotaLocked(); err != nil {
		logError("job quota: %v", err)
	}
	for client, bucket := range m.buckets {
		if now.Sub(bucket.at).Seconds()*m.cfg.SubmitRate >= float64(m.cfg.SubmitBurst) {
			delete(m.buckets, client)
		}
	}
	m.mu.Unlock()
	var old []*Job
	m.mu.Lock()
	for id, retainUntil := range m.expired {
		if !now.Before(retainUntil) {
			delete(m.expired, id)
		}
	}
	for _, j := range m.jobs {
		j.mu.Lock()
		ttl := baseTTL
		if j.speculativeLocked() && (ttl == 0 || ttl > speculativeTTL) {
			ttl = speculativeTTL
		}
		if ttl > 0 && j.state.Finished() && now.Sub(j.finished) > ttl {
			old = append(old, j)
		}
		j.mu.Unlock()
	}
	m.mu.Unlock()
	for _, j := range old {
		m.mu.Lock()
		if m.jobs[j.ID] == j {
			if err := m.removeLocked(j); err != nil {
				logError("expire job %s: %v", j.ID, err)
			} else {
				m.expired[j.ID] = now.Add(max(baseTTL, time.Hour))
			}
		}
		m.mu.Unlock()
	}
}

func (m *JobManager) toolArgs(j *Job) []string {
	r := j.Request
	in := filepath.Join(j.Dir, "input")
	if r.Explode {
		return []string{"--explode-3mf", filepath.Join(in, r.Files[0]), j.ExplodedDir()}
	}
	if r.MeshOp == "export" {
		if r.ExportFormat == "drc" {
			args := []string{"--export-drc", filepath.Join(in, r.Files[0]), j.OutputPath(meshExt(r))}
			if r.DracoBits > 0 {
				args = append(args, "--bits", strconv.Itoa(r.DracoBits))
			}
			return args
		}
		return []string{"--export-3mf-generic", filepath.Join(in, r.Files[0]), j.OutputPath(meshExt(r))}
	}
	if r.MeshOp == "boolean" {
		return []string{"--mesh-boolean", r.BooleanOp, "--a", filepath.Join(in, r.Files[0]), "--b", filepath.Join(in, r.Files[1]), j.OutputPath("stl")}
	}
	if r.MeshOp == "svg" {
		args := append([]string{"--emboss-svg", filepath.Join(in, r.Files[0]), j.OutputPath("stl")}, r.Text...)
		if len(r.TextSurface) > 0 {
			args = append(append(args, "--use-surface", "--surface", filepath.Join(in, r.Files[1])), r.TextSurface...)
		}
		return args
	}
	if r.MeshOp == "text" {
		args := append([]string{"--emboss-text", j.OutputPath("stl"), "--profiles", filepath.Join(m.cfg.Resources, "profiles")}, r.Text...)
		if len(r.TextSurface) > 0 {
			args = append(append(args, "--use-surface", "--surface", filepath.Join(in, r.Files[0])), r.TextSurface...)
		}
		return args
	}
	if r.MeshOp != "" {
		args := []string{"--" + r.MeshOp + "-mesh", filepath.Join(in, r.Files[0]), j.OutputPath("stl")}
		if r.SimplifyMaxError > 0 {
			args = append(args, "--max-error", strconv.FormatFloat(r.SimplifyMaxError, 'f', -1, 64))
		}
		if r.SimplifyTriangles > 0 {
			args = append(args, "--triangles", strconv.Itoa(r.SimplifyTriangles))
		} else if r.SimplifyRatio > 0 {
			args = append(args, "--ratio", strconv.FormatFloat(r.SimplifyRatio, 'f', -1, 64))
		}
		return args
	}
	args := []string{
		"--profiles", filepath.Join(m.cfg.Resources, "profiles"),
		"--catalog", filepath.Join(m.cfg.Resources, "catalog"),
		"--datadir", filepath.Join(j.Dir, "datadir"),
		"--printer", r.Printer,
		"--process", r.Process,
	}
	args = append(args, stageCacheArgs(m)...)
	if (r.LowMemory || m.cfg.live().LowMemory) && engineOffers(m.cfg.Tool, "--low-memory") {
		args = append(args, "--low-memory")
	}
	if r.StepLinearDeflection > 0 {
		args = append(args, "--step-linear-deflection", strconv.FormatFloat(r.StepLinearDeflection, 'f', -1, 64))
	}
	if r.StepAngleDeflection > 0 {
		args = append(args, "--step-angle-deflection", strconv.FormatFloat(r.StepAngleDeflection, 'f', -1, 64))
	}
	if r.StepSplitCompound {
		args = append(args, "--step-split-compound")
	}
	if r.AutoOrient {
		args = append(args, "--auto-orient")
	}
	for _, f := range r.Filaments {
		args = append(args, "--filament", f)
	}
	if len(r.Overrides) > 0 {
		args = append(args, "--set-file", j.SettingsPath())
	}
	for _, e := range r.Events {
		args = append(args, "--event", e)
	}
	if r.Orient {
		flag := "--orient-only"
		if r.OrientScores {
			flag = "--orient-scores"
		}
		return append(args, flag, filepath.Join(in, r.Files[0]))
	}
	if r.Cut != "" {
		output := "stl"
		if r.Output == "3mf" {
			output = "3mf"
		}
		args = append(args, "--cut-only", r.Cut, "--cut-keep", r.CutKeep, "-o", j.OutputPath(output))
		if r.CutPlaceLower {
			args = append(args, "--cut-place-lower")
		}
		if r.CutConnectors != "" {
			args = append(args, "--cut-connectors", r.CutConnectors)
		}
		if r.CutDovetail != "" {
			args = append(args, "--cut-mode", "dovetail", "--cut-dovetail", r.CutDovetail)
		}
		return append(args, filepath.Join(in, r.Files[0]))
	}
	if r.Arrange {
		args = append(args, "--arrange-only", j.OutputPath("json"))
		if r.ArrangeSpacing > 0 {
			args = append(args, "--arrange-spacing", strconv.FormatFloat(r.ArrangeSpacing, 'f', -1, 64))
		}
		if r.ArrangeNoRotation {
			args = append(args, "--arrange-no-rotation")
		}
		if r.ArrangeMaterials != "" {
			args = append(args, "--arrange-multi-materials", r.ArrangeMaterials)
		}
		return append(args, "--plate", filepath.Join(in, "plate.json"))
	}
	if r.WipeTower {
		return append(args, "--wipe-tower-only", j.OutputPath("json"), "--plate", filepath.Join(in, "plate.json"))
	}
	if r.Output == "plan-tops" || r.Output == "stress-preview" || r.Output == "strength-orient" {
		flag := "--" + r.Output
		if r.Output == "strength-orient" {
			flag = "--orient-for-strength"
		}
		args = append(args, flag, j.OutputPath("json"))
		if r.Plate {
			return append(args, "--plate", filepath.Join(in, "plate.json"))
		}
		return append(args, filepath.Join(in, r.Files[0]))
	}
	if r.Output == "patch-preview" {
		args = append(args, "--patch-preview", j.OutputPath("json"), "--patch-preview-budget", strconv.FormatFloat(r.PreviewBudget, 'f', -1, 64))
		if r.Plate {
			return append(args, "--plate", filepath.Join(in, "plate.json"))
		}
		return append(args, filepath.Join(in, r.Files[0]))
	}
	args = append(args, "--moves-out", j.ExtendedMovesPath(), "--moves-extended", "--progress")
	if r.Output == "3mf" {
		args = append(args, "--save-3mf", j.OutputPath("3mf"))
	} else {
		args = append(args, "--json", j.OutputPath("json"), "-o", j.OutputPath("gcode"))
		args = append(args, "--surface-grid")
		if r.Calib == "" && engineOffers(m.cfg.Tool, "--preflight-json") {
			args = append(args, "--preflight-json", j.OutputPath("preflight.json"))
		}
	}
	if r.Output == "gcode.3mf" {
		args = append(args, "--gcode-3mf", j.OutputPath("gcode.3mf"))
	}
	if r.PlateIndex > 0 && r.Output != "3mf" {
		args = append(args, "--plate-index", fmt.Sprint(r.PlateIndex))
	}
	if r.ForcePlanar {
		args = append(args, "--force-planar")
	}
	if r.Floating {
		args = append(args, "--floating")
	}
	if r.Stiffness {
		args = append(args, "--stiffness")
	}
	if r.AllowMixedTemperatures {
		args = append(args, "--allow-mixed-temperatures")
	}
	if r.Edits {
		args = append(args, "--edit", filepath.Join(in, "edits.json"))
	}
	if r.Calib != "" {
		args = append(args, "--calib", r.Calib)
		if r.CalibParams != "" {
			args = append(args, "--calib-params", r.CalibParams)
		}
		if r.CalibHead != "" {
			args = append(args, "--calib-head", r.CalibHead)
		}
	} else if r.Plate {
		args = append(args, "--plate", filepath.Join(in, "plate.json"))
	} else {
		args = append(args, filepath.Join(in, r.Files[0]))
	}
	return args
}

func (m *JobManager) run(ctx context.Context, j *Job) {
	started := time.Now()
	m.execute(ctx, j)
	j.mu.Lock()
	state, reason, exit := j.state, j.errMsg, j.exitCode
	j.mu.Unlock()
	elapsed := time.Since(started).Round(time.Second)
	switch {
	case state == StateDone && exit != nil:
		log.Printf("job %s done in %s (exit %d)", j.ID, elapsed, *exit)
	case state == StateDone:
		log.Printf("job %s done in %s", j.ID, elapsed)
	case state == StateFailed:
		code := "no exit"
		if exit != nil {
			code = fmt.Sprintf("exit %d", *exit)
		}
		logError("job %s failed after %s (%s): %s", j.ID, elapsed, code, reason)
	case state == StateCancelled:
		log.Printf("job %s cancelled after %s", j.ID, elapsed)
	case state.Finished():
		logWarn("job %s %s after %s: %s", j.ID, state, elapsed, reason)
	}
}

func (m *JobManager) execute(ctx context.Context, j *Job) {
	cancel := func() {}
	live := m.cfg.live()
	if live.JobTimeout > 0 {
		ctx, cancel = context.WithTimeout(ctx, live.JobTimeout)
	}
	defer cancel()
	if j.Request.SupportFins {
		m.runSupportFins(ctx, j)
		return
	}
	if ctx.Err() != nil {
		j.setState(StateInterrupted, "worker interrupted before preparation")
		return
	}
	j.log("server", "progress preparing 0")
	if err := j.writeSettings(); err != nil {
		j.failWith("slice_setup_failed", "cannot write the job settings: "+err.Error())
		return
	}
	args := m.toolArgs(j)
	j.log("server", "nonplanar_slice_tool "+quoteArgs(args))
	j.log("server", fmt.Sprintf("argv_chars %d", len(m.cfg.Tool)+1+len(quoteArgs(args))))
	if restoreJobResult(m, j, args) {
		return
	}
	if overlayOutput(j.Request.Output) && m.previewCached(j, args) {
		return
	}
	what := j.Request.Filename
	if what == "" {
		what = j.Request.Calib
	}
	log.Printf("job %s: %s -> %s (%s)", j.ID, what, j.Request.Output, j.Request.Printer)

	if err := copyUserHeads(m.cfg, filepath.Join(j.Dir, "datadir")); err != nil {
		j.failWith("slice_setup_failed", "cannot copy the user heads: "+err.Error())
		return
	}
	var rotation []float64
	var scores []map[string]any
	var pieces []map[string]any
	var meshRecord []byte
	var lastErr lastLines
	var published sync.WaitGroup
	var previewStarted bool
	onOutput := func(l string) {
		j.log("stdout", l)
		if l == "progress json 100" && !previewStarted && previewableRequest(j.Request) {
			previewStarted = true
			published.Add(1)
			go func() {
				defer published.Done()
				m.publishResult(j)
			}()
		}
		if j.Request.MeshOp != "" && strings.HasPrefix(l, "{") && json.Valid([]byte(l)) {
			meshRecord = []byte(l)
		}
		if j.Request.OrientScores {
			if score := orientScoreLine(l); score != nil {
				scores = append(scores, score)
			}
		}
		if j.Request.Orient && strings.HasPrefix(l, "auto_orient_rotation ") {
			fields := strings.Fields(l)[1:]
			if len(fields) == 9 {
				values := make([]float64, 9)
				for i, field := range fields {
					value, err := strconv.ParseFloat(field, 64)
					if err != nil || math.IsNaN(value) || math.IsInf(value, 0) {
						return
					}
					values[i] = value
				}
				rotation = values
			}
		}
		if f := strings.Fields(l); j.Request.Cut != "" && len(f) == 8 && f[0] == "cut_piece" && f[2] == "triangles" && f[4] == "open_edges" && f[6] == "volume_mm3" {
			triangles, e1 := strconv.Atoi(f[3])
			open, e2 := strconv.Atoi(f[5])
			volume, e3 := strconv.ParseFloat(f[7], 64)
			if e1 == nil && e2 == nil && e3 == nil && validPiece(f[1]) && !math.IsNaN(volume) && !math.IsInf(volume, 0) {
				pieces = append(pieces, map[string]any{"side": f[1], "triangles": triangles, "open_edges": open, "volume_mm3": volume})
			}
		} else if j.Request.Cut != "" && len(f) == 14 && f[0] == "cut_frame" {
			frame := make([]float64, 12)
			for i := range frame {
				value, err := strconv.ParseFloat(f[i+2], 64)
				if err != nil || math.IsNaN(value) || math.IsInf(value, 0) {
					return
				}
				frame[i] = value
			}
			for _, p := range pieces {
				if p["side"] == f[1] {
					p["frame"] = frame
				}
			}
		}
	}
	onError := func(l string) { lastErr.add(l); j.log("stderr", l) }
	if !j.setState(StateSlicing, "") {
		return
	}
	code, served := 0, false
	var waitErr error
	if m.liveJob(j) {
		code, served = m.runLive(ctx, j, args, func(stream, l string) {
			if stream == "stdout" {
				onOutput(l)
			} else {
				onError(l)
			}
		})
		if served && code != 0 {
			waitErr = fmt.Errorf("exit status %d", code)
		}
	}
	if !served {
		lastErr = lastLines{}
		if code, waitErr = m.runEngine(ctx, j, args, onOutput, onError); code == engineNotStarted {
			return
		}
	}
	published.Wait()

	j.mu.Lock()
	j.exitCode = &code
	j.mu.Unlock()
	raw, recordErr := os.ReadFile(j.OutputPath("json"))
	if j.Request.Explode {
		raw, recordErr = os.ReadFile(filepath.Join(j.ExplodedDir(), "plate.json"))
	} else if j.Request.OrientScores {
		raw, recordErr = json.Marshal(map[string]any{"schema": "orca.orient-scores.v1", "scores": scores})
		if len(scores) == 0 {
			recordErr = errors.New("missing native orientation scores")
		}
	} else if j.Request.Orient {
		if len(rotation) == 9 {
			raw, recordErr = json.Marshal(map[string]any{"rotation": rotation})
		} else {
			recordErr = errors.New("missing native orientation rotation")
		}
	}
	if j.Request.MeshOp != "" {
		raw, recordErr = meshRecord, nil
		if meshRecord == nil {
			recordErr = errors.New("missing mesh operation report")
		}
	}
	if j.Request.Cut != "" {
		raw, recordErr = json.Marshal(map[string]any{"pieces": pieces})
		for _, p := range pieces {
			path := j.PiecePath(p["side"].(string))
			if j.Request.Output == "3mf" {
				path = j.OutputPath("3mf")
			}
			if _, err := os.Stat(path); err != nil {
				recordErr = errors.New("missing cut piece " + p["side"].(string))
			}
		}
		if len(pieces) == 0 {
			recordErr = errors.New("missing cut pieces")
		}
	}
	if !j.Request.Orient && j.Request.Cut == "" && j.Request.Output == "3mf" {
		recordErr = nil
		raw = nil
	}
	if recordErr == nil && j.Request.Output != "3mf" && !json.Valid(raw) {
		recordErr = errors.New("invalid slice JSON")
	}
	if recordErr == nil {
		raw = bindNativeRecord(raw, m.cfg, j)
		j.mu.Lock()
		j.slice = raw
		j.mu.Unlock()
	}
	switch {
	case errors.Is(ctx.Err(), context.Canceled):
		j.setState(StateCancelled, "cancelled")
	case errors.Is(ctx.Err(), context.DeadlineExceeded):
		j.failWith("slice_timeout", fmt.Sprintf("slicing exceeded the %s time limit", live.JobTimeout))
	case waitErr != nil:
		j.failWith(lastErr.code(waitErr), lastErr.message(waitErr))
	case recordErr != nil:
		j.failWith("slice_output_unreadable", "the slicer output could not be read: "+sanitizeToolError(recordErr))
	default:
		kind := j.Request.Output
		if j.Request.Arrange || j.Request.WipeTower {
			kind = "json"
		}
		if j.Request.MeshOp != "" {
			kind = meshExt(j.Request)
		}
		if kind == "plan-tops" {
			mapped, err := m.mapPlanFacets(ctx, j, raw)
			if err != nil {
				j.failWith("slice_output_unreadable", "the curved tops plan could not be read: "+sanitizeToolError(err))
				return
			}
			raw = mapped
			j.mu.Lock()
			j.slice = raw
			j.mu.Unlock()
		}
		if overlayOutput(kind) {
			kind = "json"
			m.keepPreview(j, args, raw)
		}
		if _, err := os.Stat(j.OutputPath(kind)); !j.Request.Orient && !j.Request.Explode && j.Request.Cut == "" && err != nil {
			j.failWith("slice_output_missing", "the slicer finished without writing "+filepath.Base(j.OutputPath(kind)))
			return
		}
		if !j.setState(StateStoring, "") {
			return
		}
		if previewableRequest(j.Request) {
			if err := packFile(j.OutputPath("gcode")); err != nil {
				log.Printf("job %s G-code left uncompressed: %v", j.ID, err)
			}
		}
		if ctx.Err() == nil {
			storeJobResult(m, j, args, raw)
		}
		j.setState(StateDone, "")
	}
}

const engineNotStarted = -1000

func (m *JobManager) runEngine(ctx context.Context, j *Job, args []string, onOutput, onError func(string)) (int, error) {
	cmd, commandErr := lineBufferedCommand(ctx, m.cfg.Tool, args)
	if commandErr != nil {
		j.failWith("slice_setup_failed", sanitizeToolError(commandErr))
		return engineNotStarted, commandErr
	}
	cmd.Dir = j.Dir
	cmd.Env = engineEnv(filepath.Join(j.Dir, "tmp"))
	if err := m.cfg.limitJobMemory(cmd); err != nil {
		j.failWith("slice_setup_failed", err.Error())
		return engineNotStarted, err
	}
	configureJobProcess(cmd)
	cmd.WaitDelay = 5 * time.Second
	stdout, stderr := newSpool(), newSpool()
	defer stdout.Close()
	defer stderr.Close()
	cmd.Stdout = stdout
	cmd.Stderr = stderr
	if err := withThreads(m.cfg.live().SliceThreads, cmd.Start); err != nil {
		switch {
		case errors.Is(ctx.Err(), context.Canceled):
			j.setState(StateCancelled, "cancelled before the slicer started")
		case errors.Is(ctx.Err(), context.DeadlineExceeded):
			j.failWith("slice_timeout", "slicing exceeded the time limit")
		default:
			j.failWith("slice_setup_failed", "cannot start the slicer: "+sanitizeToolError(err))
		}
		return engineNotStarted, err
	}
	if j.speculative() {
		lowerPriority(cmd)
	}
	var readers sync.WaitGroup
	readers.Add(2)
	go func() { defer readers.Done(); scanLines(stdout, onOutput) }()
	go func() { defer readers.Done(); scanLines(stderr, onError) }()
	waitErr := cmd.Wait()
	if cmd.Cancel != nil {
		cmd.Cancel()
	}
	stdout.Close()
	stderr.Close()
	readers.Wait()
	return cmd.ProcessState.ExitCode(), waitErr
}

func overlayOutput(output string) bool {
	return output == "patch-preview" || output == "plan-tops" || output == "stress-preview" || output == "strength-orient"
}

func previewableRequest(r JobRequest) bool {
	return (r.Output == "gcode" || r.Output == "gcode.3mf") && !r.Orient && !r.OrientScores && !r.Explode && r.Cut == "" &&
		r.MeshOp == "" && !r.Arrange && !r.WipeTower
}

func (m *JobManager) publishResult(j *Job) {
	raw, err := os.ReadFile(j.OutputPath("json"))
	if err != nil || !json.Valid(raw) {
		return
	}
	if _, err := os.Stat(j.ExtendedMovesPath()); err != nil {
		return
	}
	raw = bindNativeRecord(raw, m.cfg, j)
	j.mu.Lock()
	defer j.mu.Unlock()
	if j.state != StateSlicing {
		return
	}
	j.slice, j.resultReady = raw, true
	j.appendLocked(Event{Type: "result", State: j.state.legacy(), LifecycleState: j.state})
}

type spool struct {
	mu     sync.Mutex
	ready  *sync.Cond
	buf    []byte
	closed bool
}

func newSpool() *spool {
	s := &spool{}
	s.ready = sync.NewCond(&s.mu)
	return s
}

func (s *spool) Write(p []byte) (int, error) {
	s.mu.Lock()
	defer s.mu.Unlock()
	if s.closed {
		return 0, io.ErrClosedPipe
	}
	s.buf = append(s.buf, p...)
	s.ready.Signal()
	return len(p), nil
}

func (s *spool) Read(p []byte) (int, error) {
	s.mu.Lock()
	defer s.mu.Unlock()
	for len(s.buf) == 0 && !s.closed {
		s.ready.Wait()
	}
	if len(s.buf) == 0 {
		return 0, io.EOF
	}
	n := copy(p, s.buf)
	s.buf = s.buf[n:]
	return n, nil
}

func (s *spool) Close() error {
	s.mu.Lock()
	defer s.mu.Unlock()
	s.closed = true
	s.ready.Broadcast()
	return nil
}

func scanLines(r io.Reader, fn func(string)) {
	s := bufio.NewScanner(r)
	s.Buffer(make([]byte, 64<<10), 4<<20)
	for s.Scan() {
		fn(s.Text())
	}
	io.Copy(io.Discard, r)
}

type lastLines struct {
	lines                    []string
	engineCode, engineDetail string
}

func (l *lastLines) add(s string) {
	if strings.TrimSpace(s) == "" {
		return
	}
	trimmed := strings.TrimSpace(s)
	if strings.HasPrefix(trimmed, `{"warning":`) {
		return
	}
	var typed struct {
		Error *struct {
			Code   string `json:"code"`
			Detail string `json:"detail"`
		} `json:"error"`
	}
	if strings.HasPrefix(trimmed, `{"error":`) && json.Unmarshal([]byte(trimmed), &typed) == nil && typed.Error != nil && typed.Error.Code != "" {
		l.engineCode, l.engineDetail = typed.Error.Code, typed.Error.Detail
		return
	}
	l.lines = append(l.lines, s)
	if len(l.lines) > 20 {
		l.lines = l.lines[1:]
	}
}

func (l *lastLines) message(waitErr error) string {
	if l.engineDetail != "" {
		return sanitizeToolError(errors.New(l.engineDetail))
	}
	for i := len(l.lines) - 1; i >= 0; i-- {
		if strings.HasPrefix(strings.ToLower(strings.TrimSpace(l.lines[i])), "error") {
			return sanitizeToolError(errors.New(strings.TrimSpace(l.lines[i])))
		}
	}
	if len(l.lines) > 0 {
		return sanitizeToolError(errors.New(strings.TrimSpace(l.lines[len(l.lines)-1])))
	}
	return "slicer " + waitErr.Error()
}

func (l *lastLines) code(waitErr error) string {
	var exit *exec.ExitError
	switch {
	case l.engineCode != "":
		return "engine_" + l.engineCode
	case errors.As(waitErr, &exit) && exitSignal(exit) == syscall.SIGKILL:
		return "slice_out_of_memory"
	}
	return "slice_failed"
}

func exitSignal(e *exec.ExitError) syscall.Signal {
	if ws, ok := e.Sys().(syscall.WaitStatus); ok && ws.Signaled() {
		return ws.Signal()
	}
	return -1
}

func quoteArgs(args []string) string {
	q := make([]string, len(args))
	for i, a := range args {
		if a == "" || strings.ContainsAny(a, " \t\"'\\$`") {
			q[i] = "'" + strings.ReplaceAll(a, "'", `'\''`) + "'"
		} else {
			q[i] = a
		}
	}
	return strings.Join(q, " ")
}

func sanitizeToolError(err error) string {
	for {
		next := errors.Unwrap(err)
		if next == nil {
			break
		}
		err = next
	}
	return toolErrorPath.ReplaceAllStringFunc(err.Error(), func(token string) string {
		parts := toolErrorPath.FindStringSubmatch(token)
		return parts[1] + filepath.Base(strings.ReplaceAll(parts[2], "\\", "/"))
	})
}

var toolErrorPath = regexp.MustCompile(`(^|[\s"'‘(])((?:[A-Za-z]:[\\/]|/)[^\s"'’<>:]+)`)

func orientScoreLine(l string) map[string]any {
	if !strings.HasPrefix(l, "{") {
		return nil
	}
	var score map[string]any
	if json.Unmarshal([]byte(l), &score) != nil {
		return nil
	}
	if _, ok := score["original"].(bool); !ok {
		return nil
	}
	if axis, ok := score["axis"].([]any); !ok || len(axis) != 3 {
		return nil
	}
	if _, ok := score["angle_deg"].(float64); !ok {
		return nil
	}
	return score
}

type idempotencyEntry struct {
	done    chan struct{}
	job     *Job
	settled bool
}

func (m *JobManager) reserve(ctx context.Context, key string) (*Job, func(*Job), error) {
	if key == "" {
		return nil, func(*Job) {}, nil
	}
	for {
		m.mu.Lock()
		if e := m.idempotency[key]; e != nil {
			m.mu.Unlock()
			select {
			case <-ctx.Done():
				return nil, nil, ctx.Err()
			case <-e.done:
				if e.job != nil {
					return e.job, func(*Job) {}, nil
				}
				continue
			}
		}
		e := &idempotencyEntry{done: make(chan struct{})}
		m.idempotency[key] = e
		m.mu.Unlock()
		return nil, func(j *Job) {
			m.mu.Lock()
			defer m.mu.Unlock()
			if e.settled {
				logWarn("idempotency key %q settled twice; keeping its first outcome", key)
				return
			}
			e.settled = true
			e.job = j
			if j == nil {
				delete(m.idempotency, key)
			}
			close(e.done)
		}, nil
	}
}

func submissionKey(endpoint, key string) (string, error) {
	if key == "" {
		return "", nil
	}
	if len(key) > 200 {
		return "", errors.New("Idempotency-Key exceeds 200 bytes")
	}
	for _, c := range key {
		if c < 33 || c > 126 {
			return "", errors.New("Idempotency-Key must contain visible ASCII")
		}
	}
	h := sha256.Sum256([]byte(endpoint + "\x00" + key))
	return hex.EncodeToString(h[:]), nil
}

func (m *JobManager) Retry(parent *Job, client string) (*Job, error) {
	m.mu.Lock()
	defer m.mu.Unlock()
	if m.jobs[parent.ID] != parent {
		return nil, &admissionError{404, "job expired", 0}
	}
	if !parent.State().Finished() {
		return nil, &admissionError{409, "retry requires a finished job", 0}
	}
	required := append([]string{}, parent.Request.Files...)
	if parent.Request.Plate {
		required = append(required, "plate.json")
	}
	if parent.Request.Edits {
		required = append(required, "edits.json")
	}
	for _, name := range required {
		info, err := os.Stat(filepath.Join(parent.Dir, "input", name))
		if err != nil || !info.Mode().IsRegular() {
			return nil, &admissionError{410, "Oops, the original job inputs are gone! Reimport the original project before slicing again (your saved outputs are still here).", 0}
		}
	}
	j, err := m.newJobLocked(client, false)
	if err != nil {
		return nil, err
	}
	j.Request, j.RetryOf, j.Owner = parent.Request, parent.ID, parent.Owner
	if parent.background {
		j.Request.Priority = ""
	}
	entries, err := os.ReadDir(filepath.Join(parent.Dir, "input"))
	if err == nil {
		for _, e := range entries {
			if !e.Type().IsRegular() {
				err = errors.New("invalid retry input")
				break
			}
			var src, dst *os.File
			src, err = os.Open(filepath.Join(parent.Dir, "input", e.Name()))
			if err != nil {
				break
			}
			dst, err = os.OpenFile(filepath.Join(j.Dir, "input", e.Name()), os.O_WRONLY|os.O_CREATE|os.O_EXCL, 0600)
			if err == nil {
				_, err = io.Copy(dst, src)
				err = errors.Join(err, dst.Close())
			}
			src.Close()
			if err != nil {
				break
			}
		}
	}
	if err != nil {
		delete(m.uploads, j.ID)
		os.RemoveAll(j.Dir)
		return nil, err
	}
	return j, nil
}
