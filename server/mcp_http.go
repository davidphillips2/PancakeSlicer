package main

import (
	"bytes"
	"context"
	"errors"
	"io"
	"net/http"
	"slices"
	"strings"

	"github.com/OrcaSlicer/OrcaSlicer/server/cli"
)

const mcpBodyLimit = 96 << 20

type mcpMux interface {
	http.Handler
	HandleFunc(pattern string, handler func(http.ResponseWriter, *http.Request))
}

func (s *Server) mcpRoutes(mux mcpMux) {
	inner := s.middleware(mux)
	names := &mcpNames{}
	mux.HandleFunc("/mcp", func(w http.ResponseWriter, r *http.Request) { s.serveMCP(w, r, inner, names) })
	missing := func(w http.ResponseWriter, _ *http.Request) { fail(w, 404, "unknown_api_endpoint") }
	for _, name := range []string{"oauth-protected-resource", "oauth-authorization-server", "openid-configuration"} {
		mux.HandleFunc("/.well-known/"+name, missing)
		mux.HandleFunc("/.well-known/"+name+"/", missing)
	}
}

func (s *Server) serveMCP(w http.ResponseWriter, r *http.Request, inner http.Handler, names *mcpNames) {
	w.Header().Set("Cache-Control", "no-store")
	host := &mcpHost{server: s, handler: inner, from: r}
	if s.tokens.required() {
		client := s.clientIP(r)
		if host.token = s.tokens.identify(r); host.token == nil {
			if strings.HasPrefix(r.Header.Get("Authorization"), "Bearer ") {
				if s.tokens.throttled(client) {
					fail(w, 429, "access_token_throttled")
					return
				}
				s.tokens.authFailed(client)
			}
			w.Header().Set("WWW-Authenticate", "Bearer")
			fail(w, 401, "access_token_required")
			return
		}
		bound, release := s.tokens.bind(r, host.token)
		defer release()
		r = bound
		host.from = r
	}
	if r.Method != http.MethodPost {
		w.Header().Set("Allow", "POST")
		writeJSON(w, 405, mcpResponse{JSONRPC: "2.0", ID: []byte("null"), Error: &mcpError{Code: -32000, Message: "send JSON-RPC messages with POST; this server opens no event stream"}})
		return
	}
	refuse := func(status, code int, message string) {
		writeJSON(w, status, mcpResponse{JSONRPC: "2.0", ID: []byte("null"), Error: &mcpError{Code: code, Message: message}})
	}
	if version := r.Header.Get("MCP-Protocol-Version"); version != "" && !slices.Contains(mcpProtocols, version) {
		refuse(400, -32600, "unsupported MCP-Protocol-Version, use one of "+strings.Join(mcpProtocols, ", "))
		return
	}
	raw, err := io.ReadAll(http.MaxBytesReader(w, r.Body, mcpBodyLimit))
	if err != nil {
		var large *http.MaxBytesError
		if errors.As(err, &large) {
			refuse(413, -32600, "that message is too large; send models to /api/v1/files first")
			return
		}
		refuse(400, -32700, "couldn't read the message")
		return
	}
	if raw = bytes.TrimSpace(raw); len(raw) == 0 {
		refuse(400, -32700, "send one JSON-RPC message")
		return
	}
	requests, batch, problem := mcpMessages(raw)
	if problem != nil {
		writeJSON(w, 400, problem)
		return
	}
	bridged := r.Header.Get(cli.FilesHeader) != ""
	reply := (*mcpServer)(nil).answer(r.Context(), func(ctx context.Context) *mcpAPI {
		return &mcpAPI{ctx: ctx, transport: host, host: host, names: names, bridged: bridged}
	}, requests, batch)
	if reply == nil {
		w.WriteHeader(http.StatusAccepted)
		return
	}
	out, err := mcpEncode(reply)
	if err != nil {
		refuse(500, -32603, "couldn't write the answer")
		return
	}
	w.Header().Set("Content-Type", "application/json")
	w.WriteHeader(200)
	w.Write(out)
}
