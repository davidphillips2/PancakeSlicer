package cli

import (
	"bytes"
	"cmp"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"math"
	"os"
	"path/filepath"
	"slices"
	"strconv"
	"strings"
	"text/tabwriter"
)

func (c *call) show(method, path string, body any) error {
	var raw json.RawMessage
	if _, err := c.Do(method, path, body, nil, &raw); err != nil {
		return err
	}
	c.view(raw, c.cmd.view)
	return nil
}

func (c *call) get(path string) error { return c.show("GET", "/api/v1"+path, nil) }

func (c *call) view(raw []byte, spec string) {
	raw = bytes.TrimSpace(raw)
	if len(raw) == 0 {
		if !c.quiet {
			fmt.Fprintln(c.out, `{"ok":true}`)
		}
		return
	}
	parts := append(strings.Split(spec, "|"), "", "")
	rows, id, columns := parts[0], cmp.Or(parts[1], "id"), strings.Fields(parts[2])
	if c.quiet {
		for _, row := range table(raw, rows) {
			if v := field(row, id); v != "" {
				fmt.Fprintln(c.out, v)
			}
		}
		return
	}
	if c.json || !c.tty || !json.Valid(raw) {
		c.out.Write(append(raw, '\n'))
		return
	}
	if len(columns) == 0 {
		var b bytes.Buffer
		json.Indent(&b, raw, "", "  ")
		fmt.Fprintln(c.out, b.String())
		return
	}
	w := tabwriter.NewWriter(c.out, 0, 4, 2, ' ', 0)
	fmt.Fprintln(w, strings.ToUpper(strings.Join(columns, "\t")))
	for _, row := range table(raw, rows) {
		cells := make([]string, len(columns))
		for i, name := range columns {
			cells[i] = field(row, name)
		}
		fmt.Fprintln(w, strings.Join(cells, "\t"))
	}
	w.Flush()
}

func table(raw []byte, rows string) []map[string]any {
	if head, tail, ok := strings.Cut(rows, "+"); ok {
		return append(table(raw, head), table(raw, tail)...)
	}
	var doc any
	if json.Unmarshal(raw, &doc) != nil {
		return nil
	}
	if rows != "" {
		if m, ok := doc.(map[string]any); ok {
			doc = m[rows]
		}
	}
	var out []map[string]any
	switch v := doc.(type) {
	case []any:
		for _, item := range v {
			if m, ok := item.(map[string]any); ok {
				out = append(out, m)
			}
		}
	case map[string]any:
		if rows == "" {
			return []map[string]any{v}
		}
		keys := make([]string, 0, len(v))
		for key := range v {
			keys = append(keys, key)
		}
		slices.Sort(keys)
		for _, key := range keys {
			m, ok := v[key].(map[string]any)
			if !ok {
				m = map[string]any{"value": v[key]}
			}
			if _, has := m["id"]; !has {
				m["id"] = key
			}
			out = append(out, m)
		}
	}
	return out
}

func field(row map[string]any, path string) string {
	var v any = row
	for _, name := range strings.Split(path, ".") {
		m, ok := v.(map[string]any)
		if !ok {
			return ""
		}
		v = m[name]
	}
	switch x := v.(type) {
	case nil:
		return ""
	case string:
		return x
	case float64:
		return strconv.FormatFloat(math.Round(x*100)/100, 'f', -1, 64)
	case bool:
		return strconv.FormatBool(x)
	}
	raw, _ := json.Marshal(v)
	return string(raw)
}

func (c *call) note(format string, a ...any) {
	if !c.quiet && !c.json {
		fmt.Fprintf(c.err, format+"\n", a...)
	}
}

func (c *call) save(method, path string, body any, name string) error {
	if name == "-" {
		_, err := c.Do(method, path, body, nil, c.out)
		return err
	}
	return saveTo(name, func(w io.Writer) error {
		_, err := c.Do(method, path, body, nil, w)
		return err
	})
}

func (c *call) saved(name string, extra map[string]any) {
	if name == "-" {
		return
	}
	if !c.json {
		fmt.Fprintln(c.out, name)
		return
	}
	info := map[string]any{"path": name}
	if st, err := os.Stat(name); err == nil {
		info["bytes"] = st.Size()
	}
	for k, v := range extra {
		info[k] = v
	}
	raw, _ := json.Marshal(info)
	fmt.Fprintln(c.out, string(raw))
}

func (c *call) file(path, name string) error {
	if name == "" {
		return usage("%s needs -o FILE, or -o - for stdout", c.cmd.name)
	}
	if err := c.save("GET", "/api/v1"+path, nil, name); err != nil {
		return err
	}
	c.saved(name, nil)
	return nil
}

func place(f *os.File, name string, err error) error {
	if err == nil {
		err = f.Chmod(0o644)
	}
	if err = errors.Join(err, f.Close()); err != nil {
		var e *Error
		if errors.As(err, &e) {
			return e
		}
		return err
	}
	return os.Rename(f.Name(), name)
}

const maxData = 16 << 20

func (c *call) readData(value string) (json.RawMessage, error) {
	var raw []byte
	var err error
	switch {
	case value == "":
		return nil, nil
	case value == "-":
		raw, err = io.ReadAll(io.LimitReader(c.in, maxData))
	case value[0] == '@':
		raw, err = os.ReadFile(value[1:])
	default:
		raw = []byte(value)
	}
	if err == nil && !json.Valid(raw) {
		err = usage("--data needs valid JSON")
	}
	return raw, err
}

func (c *call) data(example string) (json.RawMessage, error) {
	raw, err := c.readData(c.str("data"))
	if err == nil && raw == nil {
		err = usage("%s needs --data, such as '%s'", c.cmd.name, example)
	}
	return raw, err
}

func (c *call) post(path, example string) error {
	raw, err := c.data(example)
	if err != nil {
		return err
	}
	return c.show("POST", "/api/v1"+path, raw)
}

func safeName(name string) (string, error) {
	if name == "" || filepath.Base(name) != name || name == "." || name == ".." || strings.ContainsAny(name, "/\\") {
		return "", fmt.Errorf("the service suggested an unsafe file name %q; pass -o to pick your own", name)
	}
	return name, nil
}
