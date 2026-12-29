package cli

import (
	"bufio"
	"bytes"
	"cmp"
	"context"
	"encoding/base64"
	"encoding/json"
	"errors"
	"io"
	"net/http"
	"slices"
	"strings"
	"sync"
	"time"
)

type message struct {
	JSONRPC string          `json:"jsonrpc"`
	ID      json.RawMessage `json:"id,omitempty"`
	Method  string          `json:"method,omitempty"`
	Params  json.RawMessage `json:"params,omitempty"`
	Result  json.RawMessage `json:"result,omitempty"`
	Error   json.RawMessage `json:"error,omitempty"`
}

type bridge struct {
	host       Host
	url, token string
	out        io.Writer
	writing    sync.Mutex
	mu         sync.Mutex
	hello      json.RawMessage
	target     string
	session    string
	protocol   string
	cancels    map[string]context.CancelFunc
}

var errNoMCP = errors.New("this server has no /mcp")

const bridgeOutput = 60 << 10

const filesHelp = "file_path and output_path are files on this computer. They are copied to and from the server for you."

const bridgeHelp = "Files on this computer go through the pancake tool, which runs the pancake command line here: " +
	`{"args":["slice","part.stl","--printer","P1S","-o","part.gcode"]}. ` +
	`Use {"args":["help"]} for every command and {"args":["preview","SLICE","-o","-"]} for an inline picture. ` +
	"Commands that move a printer or delete data need confirm=true; ask the user first."

func (c *call) mcp() error {
	b := &bridge{host: c.host, url: c.str("url"), token: c.str("token"), out: c.out, cancels: map[string]context.CancelFunc{}}
	return b.serve(c.in)
}

func (b *bridge) serve(in io.Reader) error {
	reader := bufio.NewReaderSize(in, 64<<10)
	var calls sync.WaitGroup
	defer calls.Wait()
	for {
		line, err := reader.ReadBytes('\n')
		if line = bytes.TrimSpace(line); len(line) > 0 {
			var m message
			switch {
			case line[0] == '[':
				b.fail(nil, -32600, "send one message at a time")
			case json.Unmarshal(line, &m) != nil:
				b.fail(nil, -32700, "parse error")
			case m.Method == "tools/call" || m.Method == "resources/read":
				ctx, cancel := context.WithCancel(context.Background())
				b.mu.Lock()
				b.cancels[string(m.ID)] = cancel
				b.mu.Unlock()
				calls.Add(1)
				go func() {
					defer calls.Done()
					b.handle(ctx, m, line)
					b.mu.Lock()
					delete(b.cancels, string(m.ID))
					b.mu.Unlock()
					cancel()
				}()
			default:
				b.handle(context.Background(), m, line)
			}
		}
		if err == io.EOF {
			return nil
		}
		if err != nil {
			return err
		}
	}
}

func (b *bridge) write(m message) {
	m.JSONRPC = "2.0"
	var buf bytes.Buffer
	enc := json.NewEncoder(&buf)
	enc.SetEscapeHTML(false)
	if enc.Encode(m) != nil {
		return
	}
	b.writing.Lock()
	defer b.writing.Unlock()
	b.out.Write(buf.Bytes())
}

func (b *bridge) fail(id json.RawMessage, code int, text string) {
	if len(id) == 0 {
		id = json.RawMessage("null")
	}
	raw, _ := json.Marshal(map[string]any{"code": code, "message": text})
	b.write(message{ID: id, Error: raw})
}

func (b *bridge) reply(id json.RawMessage, result any) {
	raw, err := json.Marshal(result)
	if err != nil {
		b.fail(id, -32603, err.Error())
		return
	}
	b.write(message{ID: id, Result: raw})
}

func (b *bridge) handle(ctx context.Context, m message, line []byte) {
	silent := len(m.ID) == 0 || string(m.ID) == "null"
	var finish func(message) any
	switch m.Method {
	case "initialize":
		b.mu.Lock()
		b.hello, b.target, b.session = slices.Clone(line), "", ""
		b.mu.Unlock()
		var params struct {
			ProtocolVersion string `json:"protocolVersion"`
		}
		json.Unmarshal(m.Params, &params)
		b.reply(m.ID, b.welcome(ctx, params.ProtocolVersion))
		return
	case "notifications/cancelled":
		var p struct {
			ID json.RawMessage `json:"requestId"`
		}
		json.Unmarshal(m.Params, &p)
		b.mu.Lock()
		cancel := b.cancels[string(p.ID)]
		b.mu.Unlock()
		if cancel != nil {
			cancel()
		}
	case "ping":
		b.reply(m.ID, map[string]any{})
		return
	case "tools/list":
		b.tools(ctx, m, line)
		return
	case "tools/call":
		var p struct {
			Name      string `json:"name"`
			Arguments struct {
				Args    []string `json:"args"`
				Stdin   string   `json:"stdin"`
				Confirm bool     `json:"confirm"`
			} `json:"arguments"`
		}
		var name struct {
			Name string `json:"name"`
		}
		if json.Unmarshal(m.Params, &name); name.Name == "pancake" {
			if err := json.Unmarshal(m.Params, &p); err != nil {
				b.reply(m.ID, textResult(`args is a list of words, such as ["printers","list"]`, true))
				return
			}
			b.reply(m.ID, b.runTool(p.Arguments.Args, p.Arguments.Stdin, p.Arguments.Confirm))
			return
		}
		next, local, problem := b.localFiles(ctx, line)
		if problem == nil && local != nil {
			problem = local.direct()
		}
		if problem != nil {
			b.reply(m.ID, problem)
			return
		}
		if line = next; local != nil {
			finish = func(m message) any { return local.finish(m.Result) }
		}
	}
	replies, err := b.forward(ctx, line)
	if silent || ctx.Err() != nil {
		return
	}
	if err == nil && len(replies) > 0 {
		for _, reply := range replies {
			if finish != nil && len(reply.Result) > 0 {
				b.reply(m.ID, finish(reply))
				continue
			}
			b.write(reply)
		}
		return
	}
	switch {
	case m.Method == "tools/call":
		b.reply(m.ID, textResult(cmp.Or(errText(err), "the server didn't answer")+"; the pancake tool works without it", true))
	case m.Method == "resources/list":
		b.reply(m.ID, map[string]any{"resources": []any{}})
	case m.Method == "resources/templates/list":
		b.reply(m.ID, map[string]any{"resourceTemplates": []any{}})
	case m.Method == "prompts/list":
		b.reply(m.ID, map[string]any{"prompts": []any{}})
	case errors.Is(err, errNoMCP):
		b.fail(m.ID, -32601, "method not found: "+m.Method)
	default:
		b.fail(m.ID, -32603, cmp.Or(errText(err), "the server didn't answer"))
	}
}

func errText(err error) string {
	if err == nil {
		return ""
	}
	return err.Error()
}

func (b *bridge) welcome(ctx context.Context, protocol string) any {
	ctx, cancel := context.WithTimeout(ctx, 10*time.Second)
	defer cancel()
	if replies, err := b.connect(ctx); err == nil {
		for _, reply := range replies {
			var result map[string]any
			if json.Unmarshal(reply.Result, &result) != nil || result == nil {
				continue
			}
			text, _ := result["instructions"].(string)
			result["instructions"] = strings.TrimSpace(text + "\n" + filesHelp)
			return result
		}
	}
	return map[string]any{"protocolVersion": cmp.Or(protocol, "2025-06-18"), "capabilities": map[string]any{"tools": map[string]any{}},
		"serverInfo": map[string]any{"name": "pancakeslicer", "version": b.host.Version}, "instructions": "PancakeSlicer slices models and runs 3D printers. " + bridgeHelp}
}

func (b *bridge) connect(ctx context.Context) ([]message, error) {
	b.mu.Lock()
	hello := b.hello
	b.mu.Unlock()
	if hello == nil {
		return nil, errNoMCP
	}
	replies, session, err := b.post(ctx, hello, "")
	if err != nil {
		return nil, err
	}
	var protocol struct {
		ProtocolVersion string `json:"protocolVersion"`
	}
	for _, reply := range replies {
		json.Unmarshal(reply.Result, &protocol)
	}
	b.mu.Lock()
	b.session, b.protocol, b.target = session, protocol.ProtocolVersion, b.endpoint().key()
	b.mu.Unlock()
	b.post(ctx, []byte(`{"jsonrpc":"2.0","method":"notifications/initialized"}`), session)
	return replies, nil
}

func (e Endpoint) key() string { return e.URL + "\n" + e.Token }

func (b *bridge) endpoint() Endpoint { return Resolve(b.url, b.token) }

func (b *bridge) forward(ctx context.Context, line []byte) ([]message, error) {
	for again := false; ; again = true {
		b.mu.Lock()
		target, session, hello := b.target, b.session, b.hello != nil
		b.mu.Unlock()
		if hello && (again || target != b.endpoint().key()) {
			if _, err := b.connect(ctx); err != nil {
				return nil, err
			}
			b.mu.Lock()
			session = b.session
			b.mu.Unlock()
		}
		replies, _, err := b.post(ctx, line, session)
		var e *Error
		if !again && hello && errors.As(err, &e) && (e.Status == 401 || session != "" && e.Status == 404) {
			continue
		}
		return replies, err
	}
}

func (b *bridge) post(ctx context.Context, line []byte, session string) ([]message, string, error) {
	c := NewClient(b.endpoint())
	defer c.HTTP.CloseIdleConnections()
	c.HTTP.Transport.(*http.Transport).ResponseHeaderTimeout = 0
	c.Ctx = ctx
	headers := map[string]string{"Accept": "application/json, text/event-stream", FilesHeader: "1"}
	b.mu.Lock()
	if session != "" {
		headers["Mcp-Session-Id"] = session
	}
	if b.protocol != "" {
		headers["MCP-Protocol-Version"] = b.protocol
	}
	b.mu.Unlock()
	resp, err := c.Open("POST", "/mcp", Body{ContentType: "application/json", Size: int64(len(line)), Reader: bytes.NewReader(line)}, headers)
	if err != nil {
		var e *Error
		if errors.As(err, &e) && (e.Status == 405 || e.Status == 404 && session == "" || e.Code == "not_the_api") {
			return nil, "", errNoMCP
		}
		return nil, "", err
	}
	defer resp.Body.Close()
	var replies []message
	add := func(raw []byte) {
		var m message
		if raw = bytes.TrimSpace(raw); len(raw) > 0 && json.Unmarshal(raw, &m) == nil {
			replies = append(replies, m)
		}
	}
	if !strings.HasPrefix(resp.Header.Get("Content-Type"), "text/event-stream") {
		raw, err := io.ReadAll(resp.Body)
		add(raw)
		return replies, resp.Header.Get("Mcp-Session-Id"), err
	}
	events := bufio.NewReader(resp.Body)
	var data []byte
	for {
		text, err := events.ReadString('\n')
		text = strings.TrimRight(text, "\r\n")
		if value, ok := strings.CutPrefix(text, "data:"); ok {
			data = append(append(data, strings.TrimPrefix(value, " ")...), '\n')
		} else if text == "" {
			add(data)
			data = nil
		}
		if err != nil {
			add(data)
			if err == io.EOF {
				err = nil
			}
			return replies, resp.Header.Get("Mcp-Session-Id"), err
		}
	}
}

func (b *bridge) tools(ctx context.Context, m message, line []byte) {
	names := make([]string, 0, len(commands))
	for _, cmd := range commands {
		if !cmd.hidden && !slices.Contains(sessionOnly, cmd.name) {
			names = append(names, cmd.name)
		}
	}
	local := map[string]any{"name": "pancake", "description": "Run a pancake command on this computer, with access to its files. args are the words after pancake; a printer is its name or part of it. " +
		"args=[\"help\",\"slice\"] explains one command. Commands: " + strings.Join(names, ", ") + ".",
		"inputSchema": map[string]any{"type": "object", "required": []string{"args"}, "properties": map[string]any{
			"args":    map[string]any{"type": "array", "items": map[string]string{"type": "string"}, "description": "Words after pancake"},
			"stdin":   map[string]string{"type": "string", "description": "Text for a - argument"},
			"confirm": map[string]string{"type": "boolean", "description": "Needed to move a printer or delete data"}}}}
	replies, err := b.forward(ctx, line)
	if err == nil {
		for _, reply := range replies {
			if len(reply.Result) > 0 {
				b.write(reply)
				return
			}
		}
	}
	b.reply(m.ID, map[string]any{"tools": []any{local}})
}

var sessionOnly = []string{"mcp", "connect", "disconnect", "install-path", "completion", "events"}

func textResult(text string, failed bool) map[string]any {
	out := map[string]any{"content": []any{map[string]string{"type": "text", "text": text}}}
	if failed {
		out["isError"] = true
	}
	return out
}

func (b *bridge) runTool(args []string, stdin string, confirm bool) any {
	if len(args) == 0 {
		return textResult(`args is missing; it is a list of words, such as ["printers","list"]`, true)
	}
	flags := map[string][]string{}
	words, err := parse(options(common), args, false, flags)
	if err != nil {
		return textResult(err.Error(), true)
	}
	if len(flags["url"])+len(flags["token"]) > 0 {
		return textResult("this session's server is fixed; leave out --url and --token", true)
	}
	if len(words) > 0 && words[0] != "help" {
		cmd, rest, err := find(words)
		if err != nil {
			return textResult(err.Error(), true)
		}
		if slices.Contains(sessionOnly, cmd.name) {
			return textResult(cmd.name+" doesn't work from here; the user can run it in a terminal", true)
		}
		acts := cmd.acts || cmd.name == "api" && len(rest) > 0 && !strings.EqualFold(rest[0], "GET")
		if acts && !confirm && flags["dry-run"] == nil && flags["h"] == nil {
			return textResult(cmd.name+" moves a printer or changes saved data. Ask the user, then pass confirm=true. --dry-run shows what it would do.", true)
		}
	}
	host := b.host
	host.url, host.token = b.url, b.token
	var stdout, stderr bytes.Buffer
	code := run(host, args, stdio{strings.NewReader(stdin), &stdout, &stderr}, false)
	raw := stdout.Bytes()
	if kind := http.DetectContentType(raw); code == 0 && strings.HasPrefix(kind, "image/") {
		return map[string]any{"content": []any{map[string]string{"type": "image", "data": base64.StdEncoding.EncodeToString(raw), "mimeType": kind}}}
	}
	text := strings.TrimSpace(string(raw))
	if len(text) > bridgeOutput {
		text = strings.ToValidUTF8(text[:bridgeOutput], "") + "\n[cut; use --search, --limit, -q or -o FILE]"
	}
	if code != 0 || text == "" {
		text = strings.TrimSpace(strings.TrimSpace(stderr.String()) + "\n" + text)
	}
	return textResult(cmp.Or(text, "ok"), code != 0)
}
