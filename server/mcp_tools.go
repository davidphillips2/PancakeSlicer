package main

import (
	"bytes"
	"encoding/json"
	"errors"
	"fmt"
	"net/http"
	"slices"
	"strconv"
	"strings"
	"sync"
	"time"
)

type mcpArg struct {
	name, kind, text string
	enum             []string
	required, files  bool
}

type mcpTool struct {
	Name, Text string
	hints      string
	args       []mcpArg
	run        func(a *mcpAPI, in mcpArgs) (any, error)
}

func arg(name, kind, text string, options ...string) mcpArg {
	out := mcpArg{name: name, kind: kind, text: text}
	for _, option := range options {
		switch option {
		case "required":
			out.required = true
		case "files":
			out.files = true
		default:
			out.enum = append(out.enum, option)
		}
	}
	return out
}

func (t *mcpTool) schema(files bool) map[string]any {
	props, required := map[string]any{}, []string{}
	for _, p := range t.args {
		if p.files && !files {
			continue
		}
		s := map[string]any{}
		switch p.kind {
		case "strings":
			s["type"], s["items"] = "array", map[string]string{"type": "string"}
		case "numbers":
			s["type"], s["items"] = "array", map[string]string{"type": "number"}
		case "objects":
			s["type"], s["items"] = "array", map[string]string{"type": "object"}
		case "json":
			s["type"] = "object"
		default:
			s["type"] = p.kind
		}
		if p.text != "" {
			s["description"] = p.text
			if !files {
				s["description"] = strings.ReplaceAll(p.text, "|file_path", "")
			}
		}
		if len(p.enum) > 0 {
			s["enum"] = p.enum
		}
		props[p.name] = s
		if p.required {
			required = append(required, p.name)
		}
	}
	out := map[string]any{"type": "object", "properties": props}
	if len(required) > 0 {
		out["required"] = required
	}
	return out
}

var mcpHints = map[string]map[string]bool{
	"read":   {"readOnlyHint": true},
	"write":  {"destructiveHint": false},
	"danger": {"destructiveHint": true},
}

var mcpToolLists [2]struct {
	once sync.Once
	raw  json.RawMessage
}

func mcpToolList(files bool) json.RawMessage {
	list := &mcpToolLists[boolInt(files)]
	list.once.Do(func() {
		tools := []map[string]any{}
		for _, t := range mcpTools() {
			tool := map[string]any{"name": t.Name, "description": t.Text, "inputSchema": t.schema(files)}
			if hints := mcpHints[t.hints]; hints != nil {
				tool["annotations"] = hints
			}
			tools = append(tools, tool)
		}
		raw, _ := mcpEncode(map[string]any{"tools": tools})
		list.raw = bytes.TrimSpace(raw)
	})
	return list.raw
}

var mcpToolIndex = sync.OnceValue(func() map[string]*mcpTool {
	out := map[string]*mcpTool{}
	for _, t := range mcpTools() {
		out[t.Name] = &t
	}
	out["profile_search"] = out["list_profiles"]
	return out
})

func mcpToolNamed(name string) *mcpTool { return mcpToolIndex()[name] }

func mcpToolNames() []string {
	out := []string{}
	for _, t := range mcpTools() {
		out = append(out, t.Name)
	}
	return out
}

type mcpArgs map[string]json.RawMessage

func (in mcpArgs) has(name string) bool { return len(in[name]) > 0 }

func (in mcpArgs) text(name string) string {
	var v string
	_ = json.Unmarshal(in[name], &v)
	return strings.TrimSpace(v)
}

func (in mcpArgs) or(name, fallback string) string {
	if v := in.text(name); v != "" {
		return v
	}
	return fallback
}

func (in mcpArgs) on(name string) bool {
	var v bool
	_ = json.Unmarshal(in[name], &v)
	return v
}

func (in mcpArgs) number(name string, fallback float64) float64 {
	v := fallback
	_ = json.Unmarshal(in[name], &v)
	return v
}

func (in mcpArgs) whole(name string, fallback int) int {
	return int(in.number(name, float64(fallback)))
}

func (in mcpArgs) list(name string) []string {
	var v []string
	_ = json.Unmarshal(in[name], &v)
	return v
}

func (in mcpArgs) pick(names ...string) map[string]any {
	out := map[string]any{}
	for _, name := range names {
		if in.has(name) {
			out[name] = in[name]
		}
	}
	return out
}

func (in mcpArgs) need(names ...string) error {
	for _, name := range names {
		if !in.has(name) || in.has(name) && string(in[name]) == `""` {
			return mcpBad("argument_missing", "call again with "+name, "%s is required here", name)
		}
	}
	return nil
}

func (in mcpArgs) confirmed(what string) error {
	if in.on("confirm") {
		return nil
	}
	return mcpBad("confirm_required", "ask the user, then call again with confirm=true", "%s needs the user's go-ahead", what)
}

func (t *mcpTool) arguments(raw json.RawMessage, files, offered bool) (mcpArgs, error) {
	in := mcpArgs{}
	if trimmed := bytes.TrimSpace(raw); len(trimmed) > 0 && string(trimmed) != "null" && json.Unmarshal(raw, &in) != nil {
		return nil, mcpBad("arguments_invalid", "send arguments as a JSON object", "%s takes a JSON object", t.Name)
	}
	names := make([]string, 0, len(t.args))
	for _, p := range t.args {
		if offered || !p.files {
			names = append(names, p.name)
		}
	}
	for name, value := range in {
		at := slices.IndexFunc(t.args, func(p mcpArg) bool { return p.name == name })
		if at < 0 {
			return nil, &mcpProblem{Message: fmt.Sprintf("%s has no argument %q", t.Name, name), Code: "argument_unknown", Known: names, Next: "call again with one of the known arguments"}
		}
		p := t.args[at]
		if p.files && !files {
			return nil, mcpBad("no_shared_files", mcpRemoteFiles, "%s only works with the stdio server, because this one can't see your files", name)
		}
		if string(value) == "null" {
			delete(in, name)
			continue
		}
		fixed, ok := p.fit(value)
		if !ok {
			return nil, mcpBad("argument_invalid", "call again with "+name+" as "+p.wanted(), "%s must be %s", name, p.wanted())
		}
		in[name] = fixed
	}
	for _, p := range t.args {
		if p.required && !in.has(p.name) && (files || !p.files) {
			return nil, &mcpProblem{Message: fmt.Sprintf("%s needs %s", t.Name, p.name), Code: "argument_missing", Known: names, Next: "call again with " + p.name}
		}
	}
	return in, nil
}

const mcpRemoteFiles = "PUT the bytes to /api/v1/files/<sha256>, or POST them to /api/v1/files, then pass sha256 and filename; or pass url or content_base64"

func (p mcpArg) wanted() string {
	switch {
	case len(p.enum) > 0:
		return "one of " + strings.Join(p.enum, ", ")
	case p.kind == "strings":
		return "a list of strings"
	case p.kind == "numbers":
		return "a list of numbers"
	case p.kind == "objects":
		return "a list of objects"
	}
	return map[string]string{"string": "text", "number": "a number", "integer": "a whole number", "boolean": "true or false", "object": "an object"}[p.kind]
}

func (p mcpArg) fit(raw json.RawMessage) (json.RawMessage, bool) {
	var text string
	quoted := json.Unmarshal(raw, &text) == nil
	first := raw[0]
	switch p.kind {
	case "string":
		if !quoted {
			if first == '{' || first == '[' {
				return nil, false
			}
			raw, _ = json.Marshal(string(raw))
			text = string(raw[1 : len(raw)-1])
		}
		if len(p.enum) > 0 {
			at := slices.IndexFunc(p.enum, func(v string) bool { return strings.EqualFold(v, strings.TrimSpace(text)) })
			if at < 0 {
				return nil, false
			}
			raw, _ = json.Marshal(p.enum[at])
		}
		return raw, true
	case "number", "integer":
		if quoted {
			raw = json.RawMessage(strings.TrimSpace(text))
		}
		v, err := strconv.ParseFloat(string(raw), 64)
		return raw, err == nil && (p.kind == "number" || v == float64(int64(v))) && json.Valid(raw)
	case "boolean":
		if quoted {
			text = strings.ToLower(strings.TrimSpace(text))
			if on, known := map[string]bool{"true": true, "yes": true, "on": true, "1": true, "false": false, "no": false, "off": false, "0": false}[text]; known {
				return json.RawMessage(strconv.FormatBool(on)), true
			}
			return nil, false
		}
		return raw, string(raw) == "true" || string(raw) == "false"
	case "strings":
		var list []any
		if json.Unmarshal(raw, &list) != nil {
			if quoted && strings.HasPrefix(strings.TrimSpace(text), "[") && json.Unmarshal([]byte(text), &list) == nil {
			} else if first == '{' {
				return nil, false
			} else if quoted {
				list = []any{text}
			} else {
				list = []any{string(raw)}
			}
		}
		out := make([]string, 0, len(list))
		for _, v := range list {
			switch x := v.(type) {
			case string:
				out = append(out, x)
			case float64:
				out = append(out, strconv.FormatFloat(x, 'f', -1, 64))
			default:
				return nil, false
			}
		}
		raw, _ = json.Marshal(out)
		return raw, true
	case "numbers":
		if quoted {
			raw = json.RawMessage("[" + strings.Trim(strings.TrimSpace(text), "[]") + "]")
		}
		var list []float64
		return raw, json.Unmarshal(raw, &list) == nil
	case "object", "objects":
		if quoted {
			raw = json.RawMessage(strings.TrimSpace(text))
		}
		if p.kind == "objects" {
			if len(raw) > 0 && raw[0] == '{' {
				raw = append(append(json.RawMessage("["), raw...), ']')
			}
			var list []map[string]json.RawMessage
			return raw, json.Unmarshal(raw, &list) == nil
		}
		var one map[string]json.RawMessage
		return raw, json.Unmarshal(raw, &one) == nil
	}
	return raw, true
}

func (t *mcpTool) usesFiles(in mcpArgs) bool {
	model := false
	for _, p := range t.args {
		if p.files && in.has(p.name) {
			return true
		}
		model = model || p.name == "sha256"
	}
	return model && !in.has("sha256") && !in.has("url") && !in.has("content_base64") || bytes.Contains(in["edits"], []byte(`"file_path"`))
}

func (m *mcpServer) forward(a *mcpAPI, t *mcpTool, in mcpArgs) (any, bool) {
	if m == nil || a.host != nil || t.usesFiles(in) {
		return nil, false
	}
	m.mu.Lock()
	alone := time.Since(m.alone) < time.Minute
	m.mu.Unlock()
	if alone {
		return nil, false
	}
	var reply struct {
		Result json.RawMessage `json:"result"`
	}
	params := map[string]any{"name": t.Name, "arguments": in}
	err := a.do("POST", "/mcp", map[string]any{"jsonrpc": "2.0", "id": 1, "method": "tools/call", "params": params}, map[string]string{"Accept": "application/json, text/event-stream"}, &reply)
	if err == nil && len(reply.Result) > 0 {
		return reply.Result, !bytes.Contains(reply.Result[:min(len(reply.Result), 200)], []byte("tool_unknown"))
	}
	var problem *mcpProblem
	if errors.As(err, &problem) && slices.Contains([]int{http.StatusNotFound, http.StatusMethodNotAllowed}, problem.Status) {
		m.mu.Lock()
		m.alone = time.Now()
		m.mu.Unlock()
		return nil, false
	}
	if err == nil {
		err = mcpBad("answer_invalid", "status", "the server's MCP endpoint sent an unexpected answer")
	}
	return mcpFailed(mcpAdvise(t.Name, in, err)), true
}
