package main

import (
	"archive/zip"
	"context"
	"encoding/xml"
	"errors"
	"io"
	"strings"
)

const (
	projectEntryLimit    = 512 << 20
	projectTotalLimit    = 1 << 30
	projectTokenLimit    = 16 << 20
	projectVertexLimit   = 8 << 20
	projectNodeLimit     = 1 << 20
	projectDepthLimit    = 256
	projectPlateLimit    = 1024
	projectNestingLimit  = 32
	projectCopyLimit     = 100_000
	projectExpandedLimit = 256 << 20
)

type projectTooLarge string

const errManyVertices = projectTooLarge("Whoa — this 3MF has way too many vertices or parts to handle.")

func (e projectTooLarge) Error() string { return string(e) }

func projectFailureStatus(err error) int {
	var large projectTooLarge
	if errors.As(err, &large) {
		return 413
	}
	return 400
}

var projectReads = make(chan struct{}, 2)

type projectArchive struct {
	*zip.ReadCloser
	ctx      context.Context
	read     int64
	vertices int
	nodes    int
}

func openProject(ctx context.Context, file string) (*projectArchive, error) {
	z, err := zip.OpenReader(file)
	if err != nil {
		return nil, err
	}
	var total uint64
	for _, f := range z.File {
		if !strings.HasSuffix(strings.ToLower(f.Name), ".model") {
			continue
		}
		if f.UncompressedSize64 > projectEntryLimit || total+f.UncompressedSize64 > projectTotalLimit {
			z.Close()
			return nil, projectTooLarge("Whoa — this 3MF gets way too big once unpacked.")
		}
		total += f.UncompressedSize64
	}
	return &projectArchive{ReadCloser: z, ctx: ctx}, nil
}

type projectReader struct {
	archive *projectArchive
	src     io.Reader
	read    int64
}

func (r *projectReader) Read(p []byte) (int, error) {
	if err := r.archive.ctx.Err(); err != nil {
		return 0, err
	}
	n, err := r.src.Read(p)
	r.read += int64(n)
	r.archive.read += int64(n)
	if r.read > projectEntryLimit || r.archive.read > projectTotalLimit {
		return 0, projectTooLarge("Whoa — this 3MF gets way too big once unpacked.")
	}
	return n, err
}

type projectTokens struct {
	archive *projectArchive
	src     *projectReader
	start   int64
	decoder *xml.Decoder
	depth   int
}

func (t *projectTokens) Read(p []byte) (int, error) {
	n, err := t.src.Read(p)
	if err == nil && t.src.read-t.start > projectTokenLimit {
		return 0, projectTooLarge("Hmm, this 3MF has a number that's way too big to handle.")
	}
	return n, err
}

func (t *projectTokens) Token() (xml.Token, error) {
	t.start = t.decoder.InputOffset()
	token, err := t.decoder.RawToken()
	switch e := token.(type) {
	case xml.StartElement:
		if t.depth++; t.depth > projectDepthLimit {
			return nil, errors.New("Whoa — this 3MF is nested too deeply to read.")
		}
		switch e.Name.Local {
		case "vertex":
			t.archive.vertices++
		case "object", "component", "item", "plate", "model_instance", "metadata", "option":
			t.archive.nodes++
		}
		if t.archive.vertices > projectVertexLimit || t.archive.nodes > projectNodeLimit {
			return nil, errManyVertices
		}
	case xml.EndElement:
		t.depth--
	}
	return token, err
}

func (a *projectArchive) decoder(r io.Reader) *xml.Decoder {
	t := &projectTokens{archive: a, src: &projectReader{archive: a, src: r}}
	t.decoder = xml.NewDecoder(t)
	return xml.NewTokenDecoder(t)
}

func (a *projectArchive) decode(f *zip.File, limit int64, out any) error {
	r, err := f.Open()
	if err != nil {
		return err
	}
	defer r.Close()
	return a.decoder(io.LimitReader(r, limit)).Decode(out)
}
