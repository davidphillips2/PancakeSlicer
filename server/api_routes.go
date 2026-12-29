package main

import (
	"net/http"
	"net/url"
	"slices"
	"strings"
)

type router interface {
	HandleFunc(pattern string, handler func(http.ResponseWriter, *http.Request))
	Handle(pattern string, handler http.Handler)
}

type routeTable struct {
	*http.ServeMux
	patterns map[string]bool
}

func newRouteTable() *routeTable {
	return &routeTable{ServeMux: http.NewServeMux(), patterns: map[string]bool{}}
}

func (t *routeTable) HandleFunc(pattern string, handler func(http.ResponseWriter, *http.Request)) {
	t.Handle(pattern, http.HandlerFunc(handler))
}

func (t *routeTable) Handle(pattern string, handler http.Handler) {
	t.patterns[pattern] = true
	t.ServeMux.Handle(pattern, handler)
}

func (t *routeTable) allowed(r *http.Request) []string {
	out := []string{}
	for _, method := range []string{"GET", "POST", "PUT", "PATCH", "DELETE"} {
		probe := r.Clone(r.Context())
		probe.Method = method
		if _, pattern := t.Handler(probe); strings.HasPrefix(pattern, method+" ") {
			out = append(out, method)
		}
	}
	return out
}

func (op apiOperation) address(r *http.Request) string {
	if op.path == mcpPath {
		return strings.TrimSuffix(requestCookiePath(r), "/") + mcpPath
	}
	return apiBase(r) + op.path
}

func (op apiOperation) pattern() string {
	if op.path == mcpPath {
		return mcpPath
	}
	path, _ := apiPath("/api/v1" + op.path)
	return strings.ToUpper(op.method) + " " + path
}

func (s *Server) activeOperations() []apiOperation {
	return slices.DeleteFunc(apiOperations(), func(op apiOperation) bool {
		return s.routes != nil && !s.routes.patterns[op.pattern()]
	})
}

func (s *Server) unknownRoute(w http.ResponseWriter, r *http.Request) {
	base := apiBase(r)
	out := map[string]any{"openapi": base + "/openapi.json", "docs": base + "/llms.txt"}
	status, problem := http.StatusNotFound, newFailure("unknown_api_endpoint")
	if methods := s.routes.allowed(r); len(methods) > 0 {
		status, problem = http.StatusMethodNotAllowed, newFailure("method_not_allowed", r.Method, strings.Join(methods, ", "))
		w.Header().Set("Allow", strings.Join(methods, ", "))
		out["allowed_methods"] = methods
	}
	out["error"], out["code"] = problem.Error, problem.Code
	writeJSON(w, status, out)
}

func canonicalAPIPath(u *url.URL) {
	canonical, _ := apiPath(u.Path)
	encoded, ok := apiPath(u.RawPath)
	u.Path, u.RawPath = canonical, ""
	if ok {
		if decoded, err := url.PathUnescape(encoded); err == nil {
			u.Path, u.RawPath = decoded, encoded
		}
	}
}

func apiLink(w http.ResponseWriter, r *http.Request, parts ...string) string {
	base := "/api"
	if versionedResponse(w) {
		base = apiBase(r)
		if parts[0] == "jobs" {
			parts = append([]string{"slices"}, parts[1:]...)
		}
	} else {
		base = strings.TrimSuffix(requestCookiePath(r), "/") + base
	}
	for _, part := range parts {
		base += "/" + url.PathEscape(part)
	}
	return base
}
