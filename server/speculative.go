package main

import (
	"log"
	"net/http"
	"time"
)

const (
	speculativeGrace = 15 * time.Second
	speculativeTTL   = 30 * time.Minute
)

func (j *Job) speculativeLocked() bool { return j.background && !j.claimed }

func (j *Job) speculative() bool {
	j.mu.Lock()
	defer j.mu.Unlock()
	return j.speculativeLocked()
}

func jobRank(j *Job) int {
	switch {
	case j.speculative():
		return 2
	case batchJob(j):
		return 1
	}
	return 0
}

func (m *JobManager) retireSpeculativeLocked(j *Job) (queued []*Job) {
	if j.Request.Session == "" || !j.background && (batchJob(j) || !previewableRequest(j.Request)) {
		return nil
	}
	for _, o := range m.jobs {
		if o == j || o.Request.Session != j.Request.Session || !o.speculative() {
			continue
		}
		if o.State().Finished() {
			if err := m.removeLocked(o); err != nil {
				log.Printf("remove speculative job %s: %v", o.ID, err)
			}
		} else if _, waiting := m.cancelLocked(o, "superseded"); waiting {
			queued = append(queued, o)
		}
	}
	return queued
}

func (m *JobManager) yieldLocked() {
	waiting := 0
	for _, q := range m.pending {
		if jobRank(q.job) == 0 {
			waiting++
		}
	}
	if waiting == 0 || m.active < m.cfg.live().MaxJobs {
		return
	}
	var running []*Job
	for _, j := range m.jobs {
		j.mu.Lock()
		switch {
		case j.state == StateCanceling:
			waiting--
		case j.speculativeLocked() && (j.state == StatePreparing || j.state == StateSlicing):
			running = append(running, j)
		}
		j.mu.Unlock()
	}
	for _, j := range running[:max(0, min(waiting, len(running)))] {
		m.cancelLocked(j, "preempted")
	}
}

func (m *JobManager) watch(j *Job) func() {
	j.mu.Lock()
	j.watchers++
	j.mu.Unlock()
	return func() {
		j.mu.Lock()
		j.watchers--
		j.mu.Unlock()
		m.expectWatcher(j)
	}
}

func (m *JobManager) expectWatcher(j *Job) {
	if !j.speculative() || j.State().Finished() {
		return
	}
	time.AfterFunc(speculativeGrace, func() {
		m.mu.Lock()
		j.mu.Lock()
		abandoned := j.watchers == 0 && j.speculativeLocked()
		j.mu.Unlock()
		queued := false
		if abandoned {
			if _, queued = m.cancelLocked(j, "abandoned"); queued {
				m.dispatchLocked()
			}
		}
		m.mu.Unlock()
		if queued {
			m.completed(j)
		}
	})
}

func (m *JobManager) Claim(j *Job) bool {
	m.mu.Lock()
	defer m.mu.Unlock()
	if m.jobs[j.ID] != j {
		return false
	}
	j.mu.Lock()
	ok := j.state == StateDone || !j.state.Finished() && j.state != StateCanceling
	if ok && j.speculativeLocked() {
		j.claimed = true
		j.persistLocked()
	}
	j.mu.Unlock()
	if ok {
		m.dispatchLocked()
	}
	return ok
}

func (s *Server) claimJob(w http.ResponseWriter, r *http.Request) {
	j := s.job(w, r)
	if j == nil {
		return
	}
	if !s.jobs.Claim(j) {
		fail(w, http.StatusConflict, "job_not_claimable")
		return
	}
	w.WriteHeader(http.StatusNoContent)
}
