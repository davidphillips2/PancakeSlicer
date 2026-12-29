package main

import (
	"archive/zip"
	"bufio"
	"bytes"
	"context"
	"encoding/json"
	"io"
	"regexp"
	"strconv"
	"strings"
	"unicode"
)

func singleLine(name string) string {
	return strings.Map(func(r rune) rune {
		if unicode.IsControl(r) || r == '\u2028' || r == '\u2029' {
			return ' '
		}
		return r
	}, name)
}

func cleanNames(raw json.RawMessage, depth int) json.RawMessage {
	raw = bytes.TrimSpace(raw)
	if depth == 0 || len(raw) == 0 {
		return raw
	}
	changed := false
	if raw[0] == '[' {
		var list []json.RawMessage
		if json.Unmarshal(raw, &list) != nil {
			return raw
		}
		for i, item := range list {
			if len(item) == 0 || item[0] != '{' {
				continue
			}
			if next := cleanNames(item, depth); !bytes.Equal(next, item) {
				list[i], changed = next, true
			}
		}
		if changed {
			return must(json.Marshal(list))
		}
		return raw
	}
	var record map[string]json.RawMessage
	if raw[0] != '{' || json.Unmarshal(raw, &record) != nil {
		return raw
	}
	for key, value := range record {
		next := value
		switch key {
		case "name":
			var name string
			if json.Unmarshal(value, &name) == nil && singleLine(name) != name {
				next = must(json.Marshal(singleLine(name)))
			}
		case "objects", "volumes", "plates":
			next = cleanNames(value, depth-1)
		}
		if !bytes.Equal(next, value) {
			record[key], changed = next, true
		}
	}
	if changed {
		return must(json.Marshal(record))
	}
	return raw
}

var (
	characterReference = regexp.MustCompile(`&#(?:[0-9]+|[xX][0-9a-fA-F]+);`)
	namedElement       = regexp.MustCompile(`<(?:[\w.-]+:)?(?:object|metadata)\s(?:[^>"']|"[^"]*"|'[^']*')*>`)
	namedMetadata      = regexp.MustCompile(`^<(?:[\w.-]+:)?metadata\s(?s:.*)\bkey\s*=\s*["'](?:name|plater_name)["']`)
	objectElement      = regexp.MustCompile(`^<(?:[\w.-]+:)?object\s`)
)

func controlReference(ref []byte) bool {
	digits, base := string(ref[2:len(ref)-1]), 10
	if digits[0] == 'x' || digits[0] == 'X' {
		digits, base = digits[1:], 16
	}
	code, err := strconv.ParseUint(digits, base, 32)
	return err == nil && (unicode.IsControl(rune(code)) || code == 0x2028 || code == 0x2029)
}

func namesObjects(entry string) bool {
	entry = strings.ToLower(entry)
	return strings.HasSuffix(entry, ".model") || entry == "metadata/model_settings.config" || entry == "metadata/slic3r_pe_model.config"
}

func (a *projectArchive) hasControlReference(f *zip.File) (bool, error) {
	src, err := f.Open()
	if err != nil {
		return false, err
	}
	defer src.Close()
	r := bufio.NewReaderSize(&projectReader{archive: a, src: src}, 64<<10)
	for {
		_, err := r.ReadSlice('&')
		if err == bufio.ErrBufferFull {
			continue
		}
		if err == io.EOF {
			return false, nil
		}
		if err != nil {
			return false, err
		}
		next, _ := r.Peek(32)
		if len(next) == 0 || next[0] != '#' {
			continue
		}
		end := bytes.IndexByte(next, ';')
		if end < 0 {
			return true, nil
		}
		if ref := append([]byte("&"), next[:end+1]...); characterReference.Match(ref) && controlReference(ref) {
			return true, nil
		}
	}
}

func cleanProjectNames(ctx context.Context, path string) error {
	a, err := openProject(ctx, path)
	if err != nil {
		return err
	}
	dirty := map[string]bool{}
	for _, f := range a.File {
		if !namesObjects(f.Name) {
			continue
		}
		found, err := a.hasControlReference(f)
		if err != nil {
			a.Close()
			return err
		}
		if found {
			dirty[f.Name] = true
		}
	}
	a.Close()
	if len(dirty) == 0 {
		return nil
	}
	_, err = rewriteProject(path, func(name string) bool { return dirty[name] }, func(data []byte) ([]byte, error) {
		return namedElement.ReplaceAllFunc(data, func(tag []byte) []byte {
			if !objectElement.Match(tag) && !namedMetadata.Match(tag) {
				return tag
			}
			return characterReference.ReplaceAllFunc(tag, func(ref []byte) []byte {
				if controlReference(ref) {
					return []byte(" ")
				}
				return ref
			})
		}), nil
	})
	return err
}
