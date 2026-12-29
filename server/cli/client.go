package cli

import (
	"bytes"
	"cmp"
	"context"
	"crypto/rand"
	"crypto/sha256"
	"encoding/base64"
	"encoding/hex"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"net"
	"net/http"
	"net/url"
	"os"
	"path/filepath"
	"slices"
	"strconv"
	"strings"
	"time"
)

const (
	ExitFailed       = 1
	ExitUsage        = 2
	ExitRefused      = 3
	ExitUnreachable  = 4
	ExitUnauthorized = 5
	ExitTimeout      = 6
	ExitNotFound     = 7
)

type Error struct {
	Exit    int
	Status  int
	Code    string
	Message string
	Problem json.RawMessage
	Retry   time.Duration
}

func (e *Error) Error() string { return e.Message }

func usage(format string, a ...any) error {
	return &Error{Exit: ExitUsage, Code: "usage", Message: fmt.Sprintf(format, a...)}
}

type Body struct {
	ContentType string
	Size        int64
	io.Reader
}

type Client struct {
	Endpoint
	HTTP   *http.Client
	Ctx    context.Context
	DryRun func(method, path string, body any) error
}

var transport = func() *http.Transport {
	t := http.DefaultTransport.(*http.Transport).Clone()
	t.DialContext = (&net.Dialer{Timeout: 10 * time.Second, KeepAlive: 30 * time.Second}).DialContext
	t.TLSHandshakeTimeout = 10 * time.Second
	t.ResponseHeaderTimeout = 2 * time.Minute
	t.MaxIdleConnsPerHost = 16
	return t
}

func NewClient(e Endpoint) *Client {
	return &Client{Endpoint: e, Ctx: context.Background(), HTTP: &http.Client{Transport: transport(), CheckRedirect: func(r *http.Request, via []*http.Request) error {
		if r.URL.Host != via[0].URL.Host || len(via) > 5 {
			return http.ErrUseLastResponse
		}
		return nil
	}}}
}

func (c *Client) Timeout(d time.Duration) context.CancelFunc {
	ctx, cancel := context.WithTimeout(context.Background(), d)
	c.Ctx = ctx
	return cancel
}

func (c *Client) request(method, path string, body any, headers map[string]string) (*http.Request, error) {
	var reader io.Reader
	contentType, size := "", int64(0)
	switch b := body.(type) {
	case nil:
	case Body:
		reader, contentType, size = io.NopCloser(b.Reader), b.ContentType, b.Size
	case *os.File:
		reader, contentType = io.NopCloser(b), "application/octet-stream"
		if info, err := b.Stat(); err == nil && info.Mode().IsRegular() {
			size = info.Size()
		}
	case io.Reader:
		reader, contentType = b, "application/octet-stream"
	default:
		raw, err := json.Marshal(b)
		if err != nil {
			return nil, err
		}
		reader, contentType = bytes.NewReader(raw), "application/json"
	}
	req, err := http.NewRequestWithContext(c.Ctx, method, c.URL+path, reader)
	if err != nil {
		return nil, usage("%v", err)
	}
	if size > 0 {
		req.ContentLength = size
	}
	if contentType != "" {
		req.Header.Set("Content-Type", contentType)
	}
	for k, v := range c.Headers {
		req.Header.Set(k, v)
	}
	if c.Token != "" {
		req.Header.Set("Authorization", "Bearer "+c.Token)
	}
	for k, v := range headers {
		req.Header.Set(k, v)
	}
	return req, nil
}

func (c *Client) Open(method, path string, body any, headers map[string]string) (*http.Response, error) {
	for tries := 0; ; tries++ {
		resp, err := c.open(method, path, body, headers)
		var e *Error
		if tries == 3 || !errors.As(err, &e) || e.Status != 429 || e.Retry <= 0 || e.Retry > 30*time.Second || !rewind(body) {
			return resp, err
		}
		select {
		case <-c.Ctx.Done():
			return resp, err
		case <-time.After(e.Retry):
		}
	}
}

func rewind(body any) bool {
	if b, ok := body.(Body); ok {
		body = b.Reader
	}
	if s, ok := body.(io.Seeker); ok {
		_, err := s.Seek(0, io.SeekStart)
		return err == nil
	}
	_, stream := body.(io.Reader)
	return !stream
}

func (c *Client) open(method, path string, body any, headers map[string]string) (*http.Response, error) {
	req, err := c.request(method, path, body, headers)
	if err != nil {
		return nil, err
	}
	resp, err := c.HTTP.Do(req)
	if err != nil {
		if errors.Is(err, context.DeadlineExceeded) {
			return nil, &Error{Exit: ExitTimeout, Code: "timeout", Message: "the service took too long to answer"}
		}
		var wrapped *url.Error
		if errors.As(err, &wrapped) {
			err = wrapped.Err
		}
		if c.URL == "" {
			return nil, &Error{Exit: ExitUnreachable, Code: "unreachable", Message: "the desktop app isn't running"}
		}
		return nil, &Error{Exit: ExitUnreachable, Code: "unreachable", Message: "couldn't reach " + c.URL + ": " + err.Error() + c.hint()}
	}
	page := strings.HasPrefix(resp.Header.Get("Content-Type"), "text/html") && (strings.HasPrefix(path, "/api/") || path == "/mcp")
	if resp.StatusCode < 300 && !page {
		return resp, nil
	}
	defer resp.Body.Close()
	if resp.StatusCode < 400 || page && resp.StatusCode != 404 {
		return resp, &Error{Exit: ExitUnauthorized, Status: resp.StatusCode, Code: "not_the_api",
			Message: c.URL + " answered with a web page instead of the API; a sign-in proxy may be in front of it (connect --header \"Key: Value\" saves the headers a proxy needs)"}
	}
	raw, _ := io.ReadAll(io.LimitReader(resp.Body, 1<<20))
	return resp, c.problem(resp, raw)
}

func (c *Client) problem(resp *http.Response, raw []byte) error {
	var p struct{ Detail, Code, Recovery, Error string }
	valid := json.Unmarshal(raw, &p) == nil
	e := &Error{Exit: ExitFailed, Status: resp.StatusCode, Code: cmp.Or(p.Code, "error"), Message: cmp.Or(p.Detail, p.Error)}
	if valid {
		e.Problem = raw
	} else if e.Message == "" && resp.StatusCode != 404 {
		e.Message = strings.TrimSpace(string(raw))
	}
	switch {
	case e.Status == 401 || e.Status == 403:
		e.Exit = ExitUnauthorized
	case strings.HasPrefix(p.Code, "printer_") || p.Code == "slot_unmatched":
		e.Exit = ExitUnreachable
	case p.Code == "collision_refused" || p.Code == "could_not_curve":
		e.Exit = ExitRefused
	case e.Status == 404 || e.Status == 410:
		e.Exit = ExitNotFound
	case e.Status == 400 || e.Status == 422:
		e.Exit = ExitUsage
	}
	e.Message = fmt.Sprintf("%s (%s, HTTP %d)", cmp.Or(e.Message, http.StatusText(e.Status)), e.Code, e.Status)
	if wait := resp.Header.Get("Retry-After"); wait != "" {
		seconds, _ := strconv.Atoi(wait)
		e.Retry = time.Duration(seconds) * time.Second
		e.Message += "; try again in " + wait + " s"
	}
	if e.Status == 401 && c.Token == "" {
		e.Message += "; pass --token or run connect URL --token TOKEN"
	}
	if e.Status == 403 && c.Source == "desktop" {
		e.Message += "; the desktop app gives this computer read and slice access, printer control is a switch in its settings, and anything else needs an admin token: connect " + c.URL + " --token TOKEN"
	}
	return e
}

func (c *Client) Do(method, path string, body any, headers map[string]string, out any) (*http.Response, error) {
	if c.DryRun != nil && method != "GET" && method != "HEAD" {
		return nil, c.DryRun(method, path, body)
	}
	resp, err := c.Open(method, path, body, headers)
	if err != nil {
		return resp, err
	}
	defer resp.Body.Close()
	switch w := out.(type) {
	case nil:
	case io.Writer:
		_, err = io.Copy(w, resp.Body)
	case *json.RawMessage:
		*w, err = io.ReadAll(resp.Body)
	default:
		err = json.NewDecoder(resp.Body).Decode(out)
	}
	if errors.Is(err, context.DeadlineExceeded) {
		err = &Error{Exit: ExitTimeout, Code: "timeout", Message: "the service took too long to answer"}
	}
	return resp, err
}

type File struct {
	Name   string `json:"name"`
	SHA256 string `json:"sha256"`
}

const hashFirst = 4 << 20

func (c *Client) Upload(path string) (File, error) {
	f, err := os.Open(path)
	if err != nil {
		return File{}, err
	}
	defer f.Close()
	info, err := f.Stat()
	if err != nil {
		return File{}, err
	}
	if !info.Mode().IsRegular() {
		return File{}, usage("%s isn't a file", path)
	}
	out := File{Name: filepath.Base(path)}
	if info.Size() >= hashFirst {
		sum := sha256.New()
		if _, err := io.Copy(sum, f); err != nil {
			return File{}, err
		}
		if _, err := f.Seek(0, io.SeekStart); err != nil {
			return File{}, err
		}
		digest := hex.EncodeToString(sum.Sum(nil))
		var answer struct {
			Missing []string `json:"missing"`
		}
		if _, err := c.Do("POST", "/api/v1/files/missing", map[string]any{"sha256": []string{digest}}, nil, &answer); err != nil {
			return File{}, err
		}
		if !slices.Contains(answer.Missing, digest) {
			out.SHA256 = digest
			return out, nil
		}
	}
	_, err = c.Do("POST", "/api/v1/files", Body{ContentType: "application/octet-stream", Size: info.Size(), Reader: f}, nil, &out)
	return out, err
}

type Connection struct {
	Printer string `json:"printer"`
	ID      string `json:"id"`
	Name    string `json:"name"`
	Kind    string `json:"kind"`
	Host    string `json:"host,omitempty"`
}

func (c *Client) Connections() ([]Connection, error) {
	var list struct {
		Connections []Connection `json:"connections"`
	}
	_, err := c.Do("GET", "/api/v1/printer-connections", nil, nil, &list)
	return list.Connections, err
}

func (c *Client) Connection(query string) (*Connection, error) {
	list, err := c.Connections()
	if err != nil {
		return nil, err
	}
	query = strings.TrimSpace(query)
	for i := range list {
		if list[i].ID == query || list[i].Printer == query {
			return &list[i], nil
		}
	}
	words := strings.Fields(strings.ToLower(query))
	var partial []*Connection
	for i := range list {
		conn := &list[i]
		if conn.Printer == "" || len(words) == 0 {
			continue
		}
		if strings.EqualFold(conn.Name, query) {
			return conn, nil
		}
		hay := strings.ToLower(conn.Name + " " + conn.Printer)
		if !slices.ContainsFunc(words, func(w string) bool { return !strings.Contains(hay, w) }) {
			partial = append(partial, conn)
		}
	}
	if len(partial) == 1 {
		return partial[0], nil
	}
	if len(partial) > 1 {
		names := make([]string, len(partial))
		for i, conn := range partial {
			names[i] = cmp.Or(conn.Name, conn.Printer)
		}
		return nil, usage("%q matches more than one printer connection: %s", query, strings.Join(names, ", "))
	}
	return nil, nil
}

func randomID() string {
	b := make([]byte, 12)
	rand.Read(b)
	return base64.RawURLEncoding.EncodeToString(b)
}

func randomHex() string {
	b := make([]byte, 12)
	rand.Read(b)
	return hex.EncodeToString(b)
}

func esc(s string) string { return url.PathEscape(s) }

func APIPath(path string) string {
	for _, prefix := range []string{"/api/", "/compat/", "/healthz", "/about", "/openapi.json", "/llms.txt", "/.well-known/", "/mcp"} {
		if strings.HasPrefix(path, prefix) {
			return path
		}
	}
	return "/api/v1" + path
}
