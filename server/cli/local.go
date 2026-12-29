package cli

import (
	"bytes"
	"cmp"
	"encoding/json"
	"errors"
	"fmt"
	"net/url"
	"os"
	"path/filepath"
	"runtime"
	"slices"
	"strings"
	"time"
)

func writeAtomic(path string, raw []byte, mode os.FileMode) error {
	if err := os.MkdirAll(filepath.Dir(path), 0o700); err != nil {
		return err
	}
	f, err := os.CreateTemp(filepath.Dir(path), ".pancake-*")
	if err != nil {
		return err
	}
	defer os.Remove(f.Name())
	_, err = f.Write(raw)
	if err = errors.Join(err, f.Chmod(mode), f.Close()); err != nil {
		return err
	}
	return os.Rename(f.Name(), path)
}

func (c *call) connectServer() error {
	if len(c.args) == 0 {
		return c.whoami()
	}
	target := strings.TrimSpace(c.args[0])
	u, err := url.Parse(target)
	if err != nil || u.Scheme != "http" && u.Scheme != "https" || u.Host == "" || u.User != nil {
		return usage("connect needs an http:// or https:// server URL")
	}
	e := Resolve(target, c.str("token"))
	if list := c.list("header"); len(list) > 0 {
		e.Headers = map[string]string{}
		for _, h := range list {
			key, value, ok := strings.Cut(h, ":")
			if !ok || strings.TrimSpace(key) == "" {
				return usage("--header takes \"Key: Value\"")
			}
			e.Headers[strings.TrimSpace(key)] = strings.TrimSpace(value)
		}
	}
	ctx := c.Ctx
	c.Client = NewClient(e)
	c.Ctx = ctx
	var health struct {
		AccessRequired bool `json:"access_required"`
	}
	if _, err := c.Do("GET", "/api/healthz", nil, nil, &health); err != nil {
		return err
	}
	if health.AccessRequired {
		if e.Token != "" {
			return &Error{Exit: ExitUnauthorized, Status: 401, Code: "unauthorized", Message: e.URL + " doesn't accept that token, so nothing was saved"}
		}
		return &Error{Exit: ExitUnauthorized, Status: 401, Code: "unauthorized", Message: e.URL + " needs a token: connect " + e.URL + " --token TOKEN"}
	}
	path, err := configPath()
	if err != nil {
		return err
	}
	if c.dry {
		c.note("would save %s to %s", e.URL, path)
		return nil
	}
	raw, err := json.MarshalIndent(e, "", "  ")
	if err != nil {
		return err
	}
	if err := writeAtomic(path, append(raw, '\n'), 0o600); err != nil {
		return err
	}
	return c.say(map[string]any{"url": e.URL, "config": path}, "connected to %s (%s)", e.URL, path)
}

func (c *call) say(fields map[string]any, format string, a ...any) error {
	if c.json {
		raw, err := json.Marshal(fields)
		fmt.Fprintln(c.out, string(raw))
		return err
	}
	if !c.quiet {
		fmt.Fprintf(c.out, format+"\n", a...)
	}
	return nil
}

func (c *call) disconnect() error {
	path, err := configPath()
	if err != nil {
		return err
	}
	if !c.dry {
		if err := os.Remove(path); err != nil && !errors.Is(err, os.ErrNotExist) {
			return err
		}
	}
	return c.say(map[string]any{"disconnected": true}, "disconnected")
}

func onPath(dir string) bool {
	return slices.ContainsFunc(filepath.SplitList(os.Getenv("PATH")), func(entry string) bool { return filepath.Clean(entry) == filepath.Clean(dir) })
}

func installDir() (string, error) {
	home, err := os.UserHomeDir()
	if err != nil {
		return "", err
	}
	if runtime.GOOS == "windows" {
		return filepath.Join(cmp.Or(os.Getenv("LOCALAPPDATA"), filepath.Join(home, "AppData", "Local")), "Microsoft", "WindowsApps"), nil
	}
	own := filepath.Join(home, ".local", "bin")
	if onPath(own) {
		return own, nil
	}
	if f, err := os.CreateTemp("/usr/local/bin", ".pancake-*"); err == nil {
		f.Close()
		os.Remove(f.Name())
		return "/usr/local/bin", nil
	}
	return own, nil
}

func movable(path string) bool {
	return runtime.GOOS == "windows" || strings.Contains(path, "/.mount_") || strings.Contains(path, "/AppTranslocation/") || strings.HasPrefix(path, "/Volumes/")
}

const installMark = "pancakeslicer command line program"

func sameFile(a, b string) bool {
	x, err := os.ReadFile(a)
	if err != nil {
		return false
	}
	y, err := os.ReadFile(b)
	return err == nil && bytes.Equal(x, y)
}

func ours(target string) bool {
	raw, err := os.ReadFile(target)
	if err == nil {
		return bytes.Contains(raw, []byte(installMark))
	}
	to, err := os.Readlink(target)
	return err == nil && filepath.Base(filepath.Dir(to)) == "cli" && strings.HasPrefix(filepath.Base(to), "pancake")
}

func (c *call) installPath() error {
	self, err := os.Executable()
	if err != nil {
		return err
	}
	if self, err = filepath.EvalSymlinks(self); err != nil {
		return err
	}
	dir := c.str("dir")
	if dir == "" {
		if dir, err = installDir(); err != nil {
			return err
		}
	}
	name := cmp.Or(c.str("name"), "pancake")
	if filepath.Base(name) != name {
		return usage("--name is a command name, not a path")
	}
	if runtime.GOOS == "windows" && !strings.HasSuffix(strings.ToLower(name), ".exe") {
		name += ".exe"
	}
	if home, err := os.UserHomeDir(); err == nil && c.on("refresh") && c.str("dir") == "" {
		for _, other := range []string{filepath.Join(home, ".local", "bin"), "/usr/local/bin"} {
			if _, err := os.Lstat(filepath.Join(other, name)); err == nil && ours(filepath.Join(other, name)) {
				dir = other
				break
			}
		}
	}
	if dir, err = filepath.Abs(dir); err != nil {
		return err
	}
	target := filepath.Join(dir, name)
	info, statErr := os.Lstat(target)
	exists := statErr == nil
	if c.on("refresh") && !exists {
		return c.say(map[string]any{"installed": false, "path": target}, "%s isn't installed", target)
	}
	if exists && !ours(target) && !c.on("force") {
		return &Error{Exit: ExitRefused, Code: "not_ours", Message: target + " is a different program; pass --name to pick another name or --force to replace it"}
	}
	if c.dry {
		return c.say(map[string]any{"dry_run": true, "path": target, "from": self}, "would install %s", target)
	}
	if c.on("remove") {
		if exists {
			if err := os.Remove(target); err != nil {
				return err
			}
		}
		return c.say(map[string]any{"installed": false, "path": target}, "removed %s", target)
	}
	if err := os.MkdirAll(dir, 0o755); err != nil {
		return err
	}
	if c.on("copy") || movable(self) || c.on("refresh") && info.Mode().IsRegular() {
		if !sameFile(target, self) {
			raw, err := os.ReadFile(self)
			if err != nil {
				return err
			}
			if err := writeAtomic(target, raw, 0o755); err != nil {
				return err
			}
		}
	} else if target != self {
		link := filepath.Join(dir, ".pancake-link-"+randomID())
		if err := os.Symlink(self, link); err != nil {
			return err
		}
		if err := os.Rename(link, target); err != nil {
			os.Remove(link)
			return err
		}
	}
	if !onPath(dir) {
		c.note("%s isn't on your PATH yet; add it to your shell profile", dir)
	}
	return c.say(map[string]any{"installed": true, "path": target, "on_path": onPath(dir)}, "%s", target)
}

const bashCompletion = `_%[2]s() {
  local IFS=$'\n'
  COMPREPLY=($(%[1]s __complete "${COMP_WORDS[@]:1:COMP_CWORD}" 2>/dev/null))
  [ ${#COMPREPLY[@]} -eq 0 ] && COMPREPLY=($(compgen -f -- "${COMP_WORDS[COMP_CWORD]}"))
}
complete -o filenames -F _%[2]s %[1]s
`

const zshCompletion = `#compdef %[1]s
_%[2]s() {
  local -a found
  found=("${(@f)$(%[1]s __complete "${(@)words[2,CURRENT]}" 2>/dev/null)}")
  if [ -n "${found[*]}" ]; then compadd -- "${found[@]}"; else _files; fi
}
compdef _%[2]s %[1]s
`

const fishCompletion = `function __%[2]s_complete
  set -l words (commandline -opc) (commandline -ct)
  %[1]s __complete $words[2..-1] 2>/dev/null
end
complete -c %[1]s -a '(__%[2]s_complete)'
`

func (c *call) completion() error {
	script := map[string]string{"bash": bashCompletion, "zsh": zshCompletion, "fish": fishCompletion}[c.args[0]]
	if script == "" {
		return usage("completion takes bash, zsh or fish")
	}
	_, err := fmt.Fprintf(c.out, script, c.host.Name, strings.ReplaceAll(c.host.Name, "-", "_"))
	return err
}

func (c *call) complete() error {
	words := c.args
	if len(words) == 0 {
		words = []string{""}
	}
	last, before := words[len(words)-1], words[:len(words)-1]
	found := map[string]bool{}
	add := func(word string) {
		if strings.HasPrefix(word, last) {
			found[word] = true
		}
	}
	var cmd *command
	if len(before) > 0 {
		cmd, _, _ = find(before)
	}
	switch {
	case strings.HasPrefix(last, "-"):
		spec := common
		if cmd != nil {
			spec += "\n" + cmd.flags
		}
		for _, o := range options(spec) {
			add(map[bool]string{true: "-", false: "--"}[len(o.name) == 1] + o.name)
		}
	case len(before) == 0:
		for _, cmd := range commands {
			if !cmd.hidden {
				head, _, _ := strings.Cut(cmd.name, " ")
				add(head)
			}
		}
	default:
		word := cmp.Or(aliases[before[0]], before[0])
		if len(before) == 1 {
			for _, cmd := range commands {
				if verb, ok := strings.CutPrefix(cmd.name, word+" "); ok {
					add(verb)
				}
			}
		}
		if len(found) == 0 && cmd != nil && (strings.HasPrefix(cmd.args, "SAVED") && len(before) == len(strings.Fields(cmd.name)) || before[len(before)-1] == "--printer") {
			c.Client = NewClient(Resolve("", ""))
			defer c.Timeout(time.Second)()
			list, _ := c.Connections()
			for _, conn := range list {
				add(conn.Name)
			}
		}
	}
	for _, word := range keys(found) {
		fmt.Fprintln(c.out, word)
	}
	return nil
}

func (c *call) versionInfo() error {
	return c.say(map[string]any{"version": c.host.Version, "os": runtime.GOOS, "arch": runtime.GOARCH}, "%s", c.host.Version)
}
