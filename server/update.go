package main

import (
	"context"
	"encoding/json"
	"fmt"
	"net/http"
	"regexp"
	"strings"
	"sync"
	"time"
)

type releaseAsset struct {
	Name string `json:"name"`
	URL  string `json:"browser_download_url"`
}
type release struct {
	Tag    string         `json:"tag_name"`
	URL    string         `json:"html_url"`
	Draft  bool           `json:"draft,omitempty"`
	Assets []releaseAsset `json:"assets"`
}

const releaseEvery, releaseRetry = 6 * time.Hour, 15 * time.Minute

const officialReleases = "ZimengXiong/PancakeSlicer"

var releaseTag = regexp.MustCompile(`^v?\d+\.\d+\.\d+`)

type releaseFeed struct {
	token  string
	mu     sync.Mutex
	source string
	latest *release
	next   time.Time
}

func (f *releaseFeed) get(ctx context.Context, source string) *release {
	f.mu.Lock()
	defer f.mu.Unlock()
	if source != f.source {
		f.source, f.latest, f.next = source, nil, time.Time{}
	}
	if source == "" || source == "off" || time.Now().Before(f.next) {
		return f.latest
	}
	latest, err := f.read(ctx)
	if err != nil {
		f.next = time.Now().Add(releaseRetry)
		return f.latest
	}
	f.latest, f.next = latest, time.Now().Add(releaseEvery)
	return f.latest
}

func (f *releaseFeed) read(ctx context.Context) (*release, error) {
	repo, path := f.source, "/releases/latest"
	switch f.source {
	case "stable":
		repo = officialReleases
	case "dev":
		repo, path = officialReleases, "/releases?per_page=20"
	}
	ctx, cancel := context.WithTimeout(ctx, 10*time.Second)
	defer cancel()
	req, err := http.NewRequestWithContext(ctx, http.MethodGet, "https://api.github.com/repos/"+repo+path, nil)
	if err != nil {
		return nil, err
	}
	req.Header.Set("Accept", "application/vnd.github+json")
	if f.token != "" {
		req.Header.Set("Authorization", "Bearer "+f.token)
	}
	res, err := http.DefaultClient.Do(req)
	if err != nil {
		return nil, err
	}
	defer res.Body.Close()
	if res.StatusCode == http.StatusNotFound {
		return nil, nil
	}
	if res.StatusCode != http.StatusOK {
		return nil, fmt.Errorf("release feed answered %s", res.Status)
	}
	body := json.NewDecoder(http.MaxBytesReader(nil, res.Body, 4<<20))
	if f.source == "dev" {
		var list []release
		if err := body.Decode(&list); err != nil {
			return nil, err
		}
		for i := range list {
			if !list[i].Draft && releaseTag.MatchString(list[i].Tag) {
				return &list[i], nil
			}
		}
		return nil, nil
	}
	var out release
	if err := body.Decode(&out); err != nil {
		return nil, err
	}
	return &out, nil
}

func (s *Server) updateRoutes(mux router) {
	feed := &releaseFeed{token: s.cfg.ReleaseToken}
	mux.HandleFunc("GET /api/update", func(w http.ResponseWriter, r *http.Request) {
		w.Header().Set("Cache-Control", "no-store")
		writeJSON(w, 200, map[string]any{"release": feed.get(context.Background(), strings.Trim(s.cfg.live().ReleaseFeed, "/"))})
	})
}
