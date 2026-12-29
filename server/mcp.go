package main

import (
	"bufio"
	"bytes"
	"context"
	"encoding/base64"
	"encoding/json"
	"errors"
	"io"
	"slices"
	"sync"
	"time"
)

type mcpRequest struct {
	JSONRPC string          `json:"jsonrpc"`
	ID      json.RawMessage `json:"id,omitempty"`
	Method  string          `json:"method"`
	Params  json.RawMessage `json:"params,omitempty"`
}

type mcpResponse struct {
	JSONRPC string          `json:"jsonrpc"`
	ID      json.RawMessage `json:"id"`
	Result  any             `json:"result,omitempty"`
	Error   *mcpError       `json:"error,omitempty"`
}

type mcpError struct {
	Code    int    `json:"code"`
	Message string `json:"message"`
	Data    any    `json:"data,omitempty"`
}

type mcpContent struct {
	Type     string `json:"type"`
	Text     string `json:"text,omitempty"`
	Data     string `json:"data,omitempty"`
	MimeType string `json:"mimeType,omitempty"`
}

type mcpCallResult struct {
	Content []mcpContent `json:"content"`
	IsError bool         `json:"isError,omitempty"`
}

var mcpProtocols = []string{"2025-11-25", "2025-06-18", "2025-03-26", "2024-11-05"}

const mcpInstructions = `PancakeSlicer: slice models (including curved, non-planar tops), inspect the result and run a fleet of 3D printers.
Start with fleet_overview for live printers and list_profiles for exact profile names. Typical print: slice_model, slice_inspect, printer_preflight, then send_job.
Tools that move hardware or delete data need confirm=true; ask the user first. Results are compact, verbose=true returns everything. Errors carry "next", the call that fixes them.
printer_credentials and api cover anything the other tools do not.`

const mcpCallLimit = 100 * time.Second
const mcpParallelCalls = 16

type mcpEndpoint struct {
	url, token string
	headers    map[string]string
}

type mcpServer struct {
	endpoint func() mcpEndpoint
	mu       sync.Mutex
	pooled   *mcpAPI
	alone    time.Time
}

func (m *mcpServer) serve(in io.Reader, out io.Writer) error {
	reader := bufio.NewReaderSize(in, 64<<10)
	var writing, running sync.Mutex
	var calls sync.WaitGroup
	cancels := map[string]context.CancelFunc{}
	slots := make(chan struct{}, mcpParallelCalls)
	ctx, stop := context.WithCancel(context.Background())
	defer calls.Wait()
	defer stop()
	write := func(v any) error {
		raw, err := mcpEncode(v)
		if err != nil {
			return err
		}
		writing.Lock()
		defer writing.Unlock()
		_, err = out.Write(raw)
		return err
	}
	var failed error
	for {
		line, err := reader.ReadBytes('\n')
		if line = bytes.TrimSpace(line); len(line) > 0 {
			requests, batch, problem := mcpMessages(line)
			if problem != nil {
				if err := write(problem); err != nil {
					return err
				}
				continue
			}
			for _, req := range requests {
				if req.Method == "notifications/cancelled" {
					var p struct {
						ID json.RawMessage `json:"requestId"`
					}
					_ = json.Unmarshal(req.Params, &p)
					running.Lock()
					if cancel := cancels[string(p.ID)]; cancel != nil {
						cancel()
					}
					running.Unlock()
				}
			}
			slow := batch || slices.ContainsFunc(requests, func(r mcpRequest) bool { return r.Method == "tools/call" || r.Method == "resources/read" })
			answer := func(ctx context.Context) error {
				if reply := m.answer(ctx, m.api, requests, batch); reply != nil && ctx.Err() == nil {
					return write(reply)
				}
				return nil
			}
			if !slow {
				if err := answer(ctx); err != nil {
					return err
				}
			} else {
				call, cancel := context.WithCancel(ctx)
				running.Lock()
				for _, req := range requests {
					cancels[string(req.ID)] = cancel
				}
				running.Unlock()
				calls.Add(1)
				slots <- struct{}{}
				go func() {
					defer func() {
						running.Lock()
						for _, req := range requests {
							delete(cancels, string(req.ID))
						}
						running.Unlock()
						cancel()
						<-slots
						calls.Done()
					}()
					if err := answer(call); err != nil {
						running.Lock()
						failed = err
						running.Unlock()
					}
				}()
			}
		}
		if err != nil {
			calls.Wait()
			running.Lock()
			defer running.Unlock()
			if errors.Is(err, io.EOF) {
				return failed
			}
			return err
		}
	}
}

func mcpEncode(v any) ([]byte, error) {
	var b bytes.Buffer
	enc := json.NewEncoder(&b)
	enc.SetEscapeHTML(false)
	err := enc.Encode(v)
	return b.Bytes(), err
}

func mcpMessages(raw []byte) ([]mcpRequest, bool, *mcpResponse) {
	refuse := func(code int, message string) *mcpResponse {
		return &mcpResponse{JSONRPC: "2.0", ID: json.RawMessage("null"), Error: &mcpError{Code: code, Message: message}}
	}
	if raw[0] == '[' {
		var list []mcpRequest
		if json.Unmarshal(raw, &list) != nil {
			return nil, true, refuse(-32700, "parse error")
		}
		if len(list) == 0 || len(list) > 100 {
			return nil, true, refuse(-32600, "a batch holds 1 to 100 messages")
		}
		return list, true, nil
	}
	var one mcpRequest
	if json.Unmarshal(raw, &one) != nil {
		return nil, false, refuse(-32700, "parse error")
	}
	return []mcpRequest{one}, false, nil
}

func (r mcpRequest) notification() bool {
	return len(r.ID) == 0 || string(r.ID) == "null" || r.Method == ""
}

func (m *mcpServer) answer(ctx context.Context, connect func(context.Context) *mcpAPI, requests []mcpRequest, batch bool) any {
	replies := make([]*mcpResponse, len(requests))
	var wg sync.WaitGroup
	for i, req := range requests {
		if req.notification() {
			continue
		}
		if len(requests) == 1 {
			reply := m.dispatch(ctx, connect, req)
			replies[i] = &reply
			continue
		}
		wg.Add(1)
		go func() {
			defer wg.Done()
			reply := m.dispatch(ctx, connect, req)
			replies[i] = &reply
		}()
	}
	wg.Wait()
	replies = slices.DeleteFunc(replies, func(r *mcpResponse) bool { return r == nil })
	switch {
	case len(replies) == 0:
		return nil
	case batch:
		return replies
	}
	return replies[0]
}

func (m *mcpServer) dispatch(ctx context.Context, connect func(context.Context) *mcpAPI, req mcpRequest) mcpResponse {
	resp := mcpResponse{JSONRPC: "2.0", ID: req.ID}
	invalid := func(message string) mcpResponse {
		resp.Error = &mcpError{Code: -32602, Message: message}
		return resp
	}
	switch req.Method {
	case "initialize":
		var p struct {
			ProtocolVersion string `json:"protocolVersion"`
		}
		_ = json.Unmarshal(req.Params, &p)
		proto := mcpProtocols[0]
		if slices.Contains(mcpProtocols, p.ProtocolVersion) {
			proto = p.ProtocolVersion
		}
		_, ver := buildVersion()
		none := map[string]any{}
		resp.Result = map[string]any{
			"protocolVersion": proto,
			"capabilities":    map[string]any{"tools": none, "resources": none, "prompts": none},
			"serverInfo":      map[string]any{"name": "pancakeslicer", "title": "PancakeSlicer", "version": ver},
			"instructions":    mcpInstructions,
		}
	case "ping":
		resp.Result = map[string]any{}
	case "tools/list":
		resp.Result = mcpToolList(connect(ctx).offers())
	case "tools/call":
		var p struct {
			Name      string          `json:"name"`
			Arguments json.RawMessage `json:"arguments"`
		}
		if json.Unmarshal(req.Params, &p) != nil || p.Name == "" {
			return invalid("tools/call needs a tool name")
		}
		ctx, cancel := context.WithTimeout(ctx, mcpCallLimit)
		defer cancel()
		resp.Result = m.callTool(connect(ctx), p.Name, p.Arguments)
	case "resources/list":
		ctx, cancel := context.WithTimeout(ctx, 5*time.Second)
		defer cancel()
		resp.Result = map[string]any{"resources": mcpResources(connect(ctx))}
	case "resources/templates/list":
		resp.Result = map[string]any{"resourceTemplates": mcpResourceTemplates}
	case "resources/read":
		var p struct {
			URI string `json:"uri"`
		}
		if json.Unmarshal(req.Params, &p) != nil || p.URI == "" {
			return invalid("resources/read needs a uri")
		}
		ctx, cancel := context.WithTimeout(ctx, mcpCallLimit)
		defer cancel()
		contents, err := mcpReadResource(connect(ctx), p.URI)
		if err != nil {
			problem := mcpProblemOf(err)
			code := -32603
			if problem.Status == 404 || problem.Code == "resource_unknown" {
				code = -32002
			}
			resp.Error = &mcpError{Code: code, Message: problem.Message, Data: problem}
			return resp
		}
		resp.Result = map[string]any{"contents": []any{contents}}
	case "prompts/list":
		resp.Result = map[string]any{"prompts": mcpPromptList()}
	case "prompts/get":
		var p struct {
			Name      string            `json:"name"`
			Arguments map[string]string `json:"arguments"`
		}
		if json.Unmarshal(req.Params, &p) != nil {
			return invalid("prompts/get needs a name and text arguments")
		}
		prompt, err := mcpPrompt(p.Name, p.Arguments)
		if err != nil {
			return invalid(err.Error())
		}
		resp.Result = prompt
	default:
		resp.Error = &mcpError{Code: -32601, Message: "method not found: " + req.Method}
	}
	return resp
}

func mcpText(v any) mcpCallResult {
	var text string
	switch x := v.(type) {
	case nil:
		text = `{"ok":true}`
	case string:
		text = x
	case json.RawMessage:
		var b bytes.Buffer
		if json.Compact(&b, x) == nil {
			text = b.String()
		} else {
			text = string(x)
		}
	default:
		raw, err := mcpEncode(v)
		if err != nil {
			return mcpFailed(err)
		}
		text = string(bytes.TrimSpace(raw))
	}
	return mcpCallResult{Content: []mcpContent{{Type: "text", Text: text}}}
}

func mcpImage(data []byte, mime string) mcpContent {
	return mcpContent{Type: "image", Data: base64.StdEncoding.EncodeToString(data), MimeType: mime}
}

func mcpFailed(err error) mcpCallResult {
	result := mcpText(mcpProblemOf(err))
	result.IsError = true
	return result
}

func (m *mcpServer) callTool(a *mcpAPI, name string, raw json.RawMessage) any {
	tool := mcpToolNamed(name)
	if tool == nil {
		return mcpFailed(&mcpProblem{Message: "there is no tool called " + name, Code: "tool_unknown", Known: mcpToolNames(), Next: "tools/list"})
	}
	args, err := tool.arguments(raw, a.files, a.offers())
	if err != nil {
		return mcpFailed(err)
	}
	if result, ok := m.forward(a, tool, args); ok {
		return result
	}
	return tool.call(a, args)
}

func (t *mcpTool) call(a *mcpAPI, args mcpArgs) mcpCallResult {
	out, err := t.run(a, args)
	if err != nil {
		return mcpFailed(mcpAdvise(t.Name, args, err))
	}
	if result, ok := out.(mcpCallResult); ok {
		return result
	}
	return mcpText(out)
}
