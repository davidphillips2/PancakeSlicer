package cli

import (
	"bytes"
	"cmp"
	"context"
	"encoding/base64"
	"encoding/json"
	"errors"
	"io"
	"os"
	"path/filepath"
	"strings"
)

const FilesHeader = "Pancake-Files"

type fields map[string]json.RawMessage

func (f fields) text(name string) string {
	var v string
	json.Unmarshal(f[name], &v)
	return strings.TrimSpace(v)
}

func (f fields) set(name string, v any) { f[name], _ = json.Marshal(v) }

type localCall struct {
	client *Client
	tool   string
	target string
	args   fields
}

func problemResult(message, code, next string) map[string]any {
	raw, _ := json.Marshal(map[string]string{"error": message, "code": code, "next": next})
	return textResult(string(raw), true)
}

func (b *bridge) localFiles(ctx context.Context, line []byte) ([]byte, *localCall, any) {
	var call, params fields
	c := &localCall{client: NewClient(b.endpoint())}
	c.client.Ctx = ctx
	if json.Unmarshal(line, &call) != nil || json.Unmarshal(call["params"], &params) != nil || json.Unmarshal(params["arguments"], &c.args) != nil || c.args == nil {
		return line, nil, nil
	}
	c.tool = params.text("name")
	swapped, err := c.swap(c.args)
	if err == nil {
		var edits []fields
		raw := c.args["edits"]
		if text := c.args.text("edits"); text != "" {
			raw = json.RawMessage(text)
		}
		if json.Unmarshal(raw, &edits) == nil {
			for _, edit := range edits {
				some, failed := c.swap(edit)
				if err = failed; err != nil {
					break
				}
				if some {
					c.args.set("edits", edits)
					swapped = true
				}
			}
		}
	}
	if err != nil {
		var e *Error
		if errors.As(err, &e) && e.Status != 0 {
			return nil, nil, problemResult(e.Message, e.Code, "the file wasn't sent; try again")
		}
		return nil, nil, problemResult(err.Error(), "file_unreadable", "check file_path; it is read on the computer running this MCP server")
	}
	if c.target = c.args.text("output_path"); c.target != "" {
		delete(c.args, "output_path")
		if c.tool == "library" {
			c.args.set("verbose", true)
		}
		swapped = true
	}
	if !swapped {
		return line, nil, nil
	}
	params.set("arguments", c.args)
	call.set("params", params)
	next, err := json.Marshal(call)
	if err != nil {
		return line, nil, nil
	}
	return next, c, nil
}

func (c *localCall) swap(args fields) (bool, error) {
	path := args.text("file_path")
	if path == "" {
		return false, nil
	}
	file, err := c.client.Upload(path)
	if err != nil {
		return false, err
	}
	delete(args, "file_path")
	args.set("sha256", file.SHA256)
	if c.tool != "api" && args.text("filename") == "" {
		args.set("filename", file.Name)
	}
	return true, nil
}

func (c *localCall) direct() any {
	if c.tool != "api" || c.target == "" {
		return nil
	}
	if method := c.args.text("method"); method != "" && !strings.EqualFold(method, "GET") {
		return problemResult("output_path only works with GET", "argument_invalid", "leave out output_path")
	}
	path := c.args.text("path")
	if !strings.HasPrefix(path, "/") || strings.HasPrefix(path, "//") {
		return problemResult("path starts with one /", "path_invalid", "api path=/openapi.json select=paths")
	}
	return c.fetch(APIPath(path))
}

func (c *localCall) fetch(path string) any {
	return c.store(func(w io.Writer) error {
		_, err := c.client.Do("GET", path, nil, nil, w)
		return err
	}, nil)
}

func (c *localCall) store(write func(io.Writer) error, extra map[string]any) any {
	if err := saveTo(c.target, write); err != nil {
		var e *Error
		if errors.As(err, &e) {
			return problemResult(e.Message, e.Code, "")
		}
		return problemResult(err.Error(), "file_unwritable", "check output_path; it is written on the computer running this MCP server")
	}
	info := map[string]any{"path": c.target}
	if st, err := os.Stat(c.target); err == nil {
		info["bytes"] = st.Size()
	}
	for k, v := range extra {
		info[k] = v
	}
	raw, _ := json.Marshal(info)
	return textResult(string(raw), false)
}

func saveTo(name string, write func(io.Writer) error) error {
	if err := os.MkdirAll(filepath.Dir(name), 0o755); err != nil {
		return err
	}
	f, err := os.CreateTemp(filepath.Dir(name), ".pancake-output-*")
	if err != nil {
		return err
	}
	defer os.Remove(f.Name())
	return place(f, name, write(f))
}

func (c *localCall) finish(raw json.RawMessage) any {
	var result struct {
		Content []struct {
			Type string `json:"type"`
			Text string `json:"text"`
			Data string `json:"data"`
		} `json:"content"`
		IsError bool `json:"isError"`
	}
	if c.target == "" || json.Unmarshal(raw, &result) != nil || result.IsError || len(result.Content) == 0 {
		return raw
	}
	info := map[string]any{}
	json.Unmarshal([]byte(result.Content[0].Text), &info)
	for _, block := range result.Content {
		if picture, err := base64.StdEncoding.DecodeString(block.Data); block.Type == "image" && err == nil {
			return c.store(func(w io.Writer) error { _, err := w.Write(picture); return err }, info)
		}
	}
	if link, _ := info["download"].(string); strings.HasPrefix(link, "/api/") {
		return c.fetch(link)
	}
	if c.tool == "library" && cmp.Or(c.args.text("action"), "get") == "export" {
		return c.store(func(w io.Writer) error {
			_, err := io.Copy(w, bytes.NewReader([]byte(result.Content[0].Text)))
			return err
		}, nil)
	}
	return raw
}
