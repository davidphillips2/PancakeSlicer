package cli

import (
	"cmp"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"os"
	"slices"
	"strconv"
	"strings"
	"time"
)

type Host struct {
	Name    string
	Version string
	Local   func(LocalOptions) (Endpoint, func(), error)
	MCP     func(url, token string, args []string) error

	url, token string
}

type stdio struct {
	in       io.Reader
	out, err io.Writer
}

type LocalOptions struct {
	Data, Tool, Resources string
	LowMemory             bool
}

type command struct {
	name, args, about string
	flags             string
	min, max          int
	view              string
	long              bool
	acts              bool
	hidden            bool
	run               func(*call) error
}

type option struct {
	name, value, about string
	many               bool
}

type call struct {
	*Client
	stdio
	host        Host
	cmd         *command
	args        []string
	flag        map[string][]string
	json, quiet bool
	dry         bool
	tty         bool
}

var errDone = errors.New("")

const common = `
json          print the API's JSON
q             print only IDs, one per line
url=URL       server to use, or "desktop" for the running desktop app
token=TOKEN   access token
timeout=TIME  longest time to wait, such as 90s or 2h
dry-run       show what would happen without changing anything
h             show help for a command`

var long = map[string]string{"quiet": "q", "help": "h", "output-file": "o"}

var aliases = map[string]string{"printer": "printers", "project": "projects", "token": "tokens", "job": "jobs", "slices": "jobs", "render": "preview",
	"reprint": "reprints", "profile": "profiles", "folder": "folders", "setting": "settings", "print-queue": "queue", "--version": "version", "-version": "version", "-v": "version"}

func options(spec string) []option {
	var out []option
	for _, line := range strings.Split(spec, "\n") {
		name, about, _ := strings.Cut(strings.TrimSpace(line), " ")
		if name == "" {
			continue
		}
		o := option{about: strings.TrimSpace(about)}
		o.name, o.value, _ = strings.Cut(name, "=")
		o.value, o.many = strings.CutSuffix(o.value, "...")
		out = append(out, o)
	}
	return out
}

func flagName(arg string) (name, value string, inline, ok bool) {
	if len(arg) < 2 || arg[0] != '-' || arg == "--" || strings.ContainsAny(arg[1:2], "0123456789.") {
		return "", "", false, false
	}
	name, value, inline = strings.Cut(strings.TrimLeft(arg, "-"), "=")
	return cmp.Or(long[name], name), value, inline, true
}

func (o option) check(value string) error {
	var err error
	switch o.value {
	case "":
		_, err = strconv.ParseBool(value)
	case "N":
		_, err = strconv.Atoi(value)
	case "MM", "DEG":
		_, err = strconv.ParseFloat(value, 64)
	case "TIME":
		var d time.Duration
		if d, err = time.ParseDuration(value); err == nil && d <= 0 {
			err = errors.New("not positive")
		}
	}
	if err != nil {
		return usage("--%s can't be %q", o.name, value)
	}
	return nil
}

func parse(known []option, args []string, strict bool, values map[string][]string) ([]string, error) {
	var rest []string
	for i := 0; i < len(args); i++ {
		if args[i] == "--" {
			if !strict {
				return append(rest, args[i:]...), nil
			}
			return append(rest, args[i+1:]...), nil
		}
		name, value, inline, ok := flagName(args[i])
		if !ok {
			rest = append(rest, args[i])
			continue
		}
		at := slices.IndexFunc(known, func(o option) bool { return o.name == name })
		if at < 0 {
			if strict {
				return nil, usage("there's no %s flag here", args[i])
			}
			rest = append(rest, args[i])
			continue
		}
		o := known[at]
		if o.value == "" && !inline {
			value = "true"
		} else if !inline {
			if i++; i == len(args) {
				return nil, usage("--%s needs a value", o.name)
			}
			value = args[i]
		}
		if err := o.check(value); err != nil {
			return nil, err
		}
		if !o.many {
			values[name] = nil
		}
		values[name] = append(values[name], value)
	}
	return rest, nil
}

func (c *call) str(name string) string {
	if v := c.flag[name]; len(v) > 0 {
		return v[0]
	}
	return ""
}
func (c *call) list(name string) []string { return c.flag[name] }
func (c *call) has(name string) bool      { return len(c.flag[name]) > 0 }
func (c *call) on(name string) bool       { v, _ := strconv.ParseBool(c.str(name)); return v }
func (c *call) num(name string) int       { v, _ := strconv.Atoi(c.str(name)); return v }
func (c *call) float(name string) float64 { v, _ := strconv.ParseFloat(c.str(name), 64); return v }
func (c *call) duration(name string, def time.Duration) time.Duration {
	if d, err := time.ParseDuration(c.str(name)); err == nil {
		return d
	}
	return def
}

func find(args []string) (*command, []string, error) {
	word := cmp.Or(aliases[args[0]], args[0])
	var group []*command
	for i := range commands {
		cmd := &commands[i]
		head, verb, sub := strings.Cut(cmd.name, " ")
		if head != word {
			continue
		}
		if sub && len(args) > 1 && args[1] == verb {
			return cmd, args[2:], nil
		}
		group = append(group, cmd)
	}
	if len(group) == 0 {
		return nil, nil, usage("there's no %q command; run help to see what's available", args[0])
	}
	first := group[0]
	if _, _, sub := strings.Cut(first.name, " "); sub && len(args) > 1 && !strings.HasPrefix(args[1], "-") {
		return nil, nil, usage("%s has no %q command; run help %s", word, args[1], word)
	}
	return first, args[1:], nil
}

func Starts(arg string) bool {
	name, _, _, flag := flagName(arg)
	return !flag || arg == "-v" || slices.Contains([]string{"url", "token", "json", "q", "h", "version", "dry-run"}, name)
}

func Main(host Host, args []string) int {
	info, err := os.Stdout.Stat()
	return run(host, args, stdio{os.Stdin, os.Stdout, os.Stderr}, err == nil && info.Mode()&os.ModeCharDevice != 0)
}

func run(host Host, args []string, std stdio, tty bool) int {
	c := &call{host: host, stdio: std, tty: tty, flag: map[string][]string{}}
	err := c.start(args)
	if err == nil || err == errDone {
		return 0
	}
	var e *Error
	if !errors.As(err, &e) {
		e = &Error{Exit: ExitFailed, Code: "error", Message: err.Error()}
	}
	if c.json {
		raw, _ := json.Marshal(map[string]any{"error": map[string]any{"code": e.Code, "status": e.Status, "exit": e.Exit, "message": e.Message, "problem": e.Problem}})
		fmt.Fprintln(std.err, string(raw))
	} else if e.Message != "" {
		fmt.Fprintln(std.err, e.Message)
	}
	return e.Exit
}

func (c *call) start(args []string) error {
	shared := options(common)
	if len(args) > 0 && args[0] == "__complete" {
		c.args = args[1:]
		return c.complete()
	}
	if at := slices.Index(args, "mcp"); at >= 0 && c.host.MCP != nil {
		if rest, err := parse(shared, args[:at], false, c.flag); err == nil && len(rest) == 0 {
			return c.host.MCP(c.str("url"), c.str("token"), args[at+1:])
		}
	}
	args, err := parse(shared, args, false, c.flag)
	c.json, c.quiet, c.dry = c.on("json"), c.on("q"), c.on("dry-run")
	if err != nil {
		return err
	}
	if len(args) == 0 || args[0] == "help" {
		return c.help(args)
	}
	cmd, args, err := find(args)
	if err != nil {
		return err
	}
	if c.on("h") {
		return c.help(append([]string{"help"}, strings.Fields(cmd.name)...))
	}
	if c.args, err = parse(options(cmd.flags), args, true, c.flag); err != nil {
		return err
	}
	if len(c.args) < cmd.min || cmd.max >= 0 && len(c.args) > max(cmd.max, cmd.min) {
		return usage("%s", strings.TrimSpace("usage: "+c.host.Name+" "+cmd.name+" "+cmd.args))
	}
	c.cmd = cmd
	c.Client = NewClient(Resolve(cmp.Or(c.str("url"), c.host.url), cmp.Or(c.str("token"), c.host.token)))
	limit := 5 * time.Minute
	if cmd.long {
		limit = time.Hour
	}
	defer c.Timeout(c.duration("timeout", limit))()
	if c.dry {
		c.DryRun = c.plan
	}
	return cmd.run(c)
}

func (c *call) plan(method, path string, body any) error {
	out := map[string]any{"dry_run": true, "method": method, "path": path}
	switch b := body.(type) {
	case nil:
	case Body:
		out["body"] = map[string]any{"content_type": b.ContentType, "bytes": b.Size}
	case *os.File:
		out["body"] = map[string]any{"file": b.Name()}
	default:
		out["body"] = b
	}
	raw, err := json.Marshal(out)
	if err != nil {
		return err
	}
	c.view(raw, "")
	return errDone
}

func Help(name string) string {
	var b strings.Builder
	fmt.Fprintf(&b, "usage: %s COMMAND [flags]\n", name)
	width, head := 0, ""
	if name == "pancakeslicer" {
		b.WriteString("       pancakeslicer serve [flags] runs the server; serve --help lists its flags\n")
	}
	for _, cmd := range commands {
		if cmd.hidden {
			continue
		}
		width = max(width, min(len(cmd.name)+len(cmd.args)+1, 46))
	}
	for _, cmd := range commands {
		if cmd.hidden {
			continue
		}
		group, _, sub := strings.Cut(cmd.name, " ")
		if !sub {
			group = "-"
		}
		if group != head {
			b.WriteByte('\n')
		}
		head = group
		fmt.Fprintf(&b, "  %-*s  %s\n", width, strings.TrimSpace(cmd.name+" "+cmd.args), cmd.about)
	}
	b.WriteString("\nEvery command takes:\n")
	writeFlags(&b, common)
	fmt.Fprintf(&b, "\nSAVED is a printer connection's name, ID or part of its name. JSON is inline JSON, @FILE or - for stdin.\n"+
		"Server: --url, then PANCAKE_URL, then connect, then the running desktop app. Token: --token or PANCAKE_TOKEN.\n"+
		"Exit codes: 0 done, 1 failed, 2 bad request, 3 refused as unsafe, 4 unreachable, 5 not allowed, 6 timed out, 7 not found.\n"+
		"Run %s COMMAND --help for a command's flags.\n", name)
	return b.String()
}

func writeFlags(b *strings.Builder, spec string) {
	for _, o := range options(spec) {
		name := "--" + o.name
		if len(o.name) == 1 {
			name = "-" + o.name
		}
		for alias, short := range long {
			if short == o.name && alias != "output-file" {
				name += ", --" + alias
			}
		}
		if o.value != "" {
			name += " " + o.value
		}
		if o.many {
			o.about += " (repeatable)"
		}
		fmt.Fprintf(b, "  %-26s  %s\n", name, o.about)
	}
}

func (c *call) help(args []string) error {
	if len(args) < 2 {
		_, err := io.WriteString(c.out, Help(c.host.Name))
		return err
	}
	word, name := cmp.Or(aliases[args[1]], args[1]), ""
	name = strings.Join(append([]string{word}, args[2:]...), " ")
	var b strings.Builder
	var matches []command
	for _, cmd := range commands {
		if cmd.name == name {
			matches = []command{cmd}
			break
		}
		if strings.HasPrefix(cmd.name, name+" ") {
			matches = append(matches, cmd)
		}
	}
	if len(matches) == 0 {
		return usage("there's no %q command; run help to see what's available", name)
	}
	for i, cmd := range matches {
		if i > 0 {
			b.WriteByte('\n')
		}
		fmt.Fprintf(&b, "%s\n  %s\n", strings.TrimSpace(c.host.Name+" "+cmd.name+" "+cmd.args), cmd.about)
		writeFlags(&b, cmd.flags)
	}
	if len(matches) == 1 {
		b.WriteString("\nEvery command takes:\n")
		writeFlags(&b, common)
	}
	_, err := io.WriteString(c.out, b.String())
	return err
}
