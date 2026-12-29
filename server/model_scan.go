package main

import (
	"archive/zip"
	"bufio"
	"bytes"
	"encoding/xml"
	"errors"
	"fmt"
	"io"
	"strconv"
)

var errPlainModel = errors.New("model part needs the full decoder")

type modelPart struct {
	outline  []byte
	vertices [][]modelVertex
	count    int
}

type modelParts map[string]*modelPart

type modelScanner struct {
	src      *bufio.Reader
	pending  []byte
	vertices [][]modelVertex
	count    int
	room     int
	err      error
}

func (parts modelParts) scan(a *projectArchive, f *zip.File) (*modelPart, error) {
	key := fmt.Sprintf("%s %08x %d", f.Name, f.CRC32, f.UncompressedSize64)
	if part, ok := parts[key]; ok {
		return part, nil
	}
	r, err := f.Open()
	if err != nil {
		return nil, err
	}
	defer r.Close()
	scan := &modelScanner{src: bufio.NewReaderSize(&projectReader{archive: a, src: r}, 1<<20), room: projectVertexLimit - a.vertices}
	before := a.read
	outline, err := io.ReadAll(io.LimitReader(scan, projectTokenLimit+1))
	if err == nil && len(outline) > projectTokenLimit {
		err = errPlainModel
	}
	if errors.Is(err, errPlainModel) {
		a.read = before
		parts[key] = nil
		return nil, nil
	}
	if err != nil {
		return nil, err
	}
	parts[key] = &modelPart{outline, scan.vertices, scan.count}
	return parts[key], nil
}

func (parts modelParts) read(a *projectArchive, f *zip.File, decode func(*xml.Decoder) error) ([][]modelVertex, error) {
	part, err := parts.scan(a, f)
	if err != nil {
		return nil, err
	}
	if part != nil {
		if a.vertices += part.count; a.vertices > projectVertexLimit {
			return nil, errManyVertices
		}
		return part.vertices, decode(a.decoder(bytes.NewReader(part.outline)))
	}
	r, err := f.Open()
	if err != nil {
		return nil, err
	}
	defer r.Close()
	return nil, decode(a.decoder(io.LimitReader(r, projectEntryLimit+1)))
}

func (s *modelScanner) Read(p []byte) (int, error) {
	for len(s.pending) == 0 {
		if s.err != nil {
			return 0, s.err
		}
		s.pending, s.err = s.next()
	}
	n := copy(p, s.pending)
	s.pending = s.pending[n:]
	return n, nil
}

func (s *modelScanner) next() ([]byte, error) {
	token, err := s.src.ReadSlice('>')
	if err == bufio.ErrBufferFull {
		return nil, errPlainModel
	}
	if err != nil {
		return token, err
	}
	if bytes.Contains(token, []byte("<!")) || bytes.Contains(token, []byte("vertexlist")) {
		return nil, errPlainModel
	}
	if bytes.HasSuffix(token, []byte("<triangles>")) {
		return s.replace(token, "</triangles>", s.dropTriangles)
	}
	if bytes.HasSuffix(token, []byte("<vertices>")) {
		return s.replace(token, "</vertices>", s.readVertices)
	}
	return token, nil
}

func (s *modelScanner) replace(open []byte, end string, body func() (string, error)) ([]byte, error) {
	out := bytes.Clone(open)
	inner, err := body()
	if err != nil {
		return nil, err
	}
	return append(append(out, inner...), end...), nil
}

func (s *modelScanner) token() ([]byte, error) {
	token, err := s.src.ReadSlice('>')
	if err == bufio.ErrBufferFull || err == io.EOF {
		return nil, errPlainModel
	}
	return token, err
}

func (s *modelScanner) dropTriangles() (string, error) {
	for {
		token, err := s.token()
		if err != nil {
			return "", err
		}
		if bytes.Contains(token, []byte("<!")) {
			return "", errPlainModel
		}
		if bytes.HasSuffix(token, []byte("</triangles>")) {
			return "", nil
		}
	}
}

func (s *modelScanner) readVertices() (string, error) {
	var list []modelVertex
	for {
		token, err := s.token()
		if err != nil {
			return "", err
		}
		token = bytes.TrimLeft(token, " \t\r\n")
		if bytes.Equal(token, []byte("</vertices>")) {
			break
		}
		if bytes.Equal(token, []byte("</vertex>")) {
			continue
		}
		v, ok := scanVertex(token)
		if !ok {
			return "", errPlainModel
		}
		if s.count++; s.count > s.room {
			return "", errManyVertices
		}
		list = append(list, v)
	}
	s.vertices = append(s.vertices, list)
	return "<vertexlist>" + strconv.Itoa(len(s.vertices)-1) + "</vertexlist>", nil
}

func scanVertex(token []byte) (v modelVertex, ok bool) {
	rest, ok := bytes.CutPrefix(token, []byte("<vertex"))
	if !ok {
		return v, false
	}
	for {
		trimmed := bytes.TrimLeft(rest, " \t\r\n")
		if len(trimmed) == 1 && trimmed[0] == '>' || len(trimmed) == 2 && trimmed[0] == '/' {
			return v, true
		}
		if len(trimmed) == len(rest) {
			return v, false
		}
		eq := bytes.IndexByte(trimmed, '=')
		if eq < 1 || eq+2 >= len(trimmed) || trimmed[eq+1] != '"' {
			return v, false
		}
		name, value := trimmed[:eq], trimmed[eq+2:]
		quote := bytes.IndexByte(value, '"')
		if quote < 0 || bytes.IndexByte(value[:quote], '&') >= 0 {
			return v, false
		}
		rest, value = value[quote+1:], value[:quote]
		if len(name) != 1 || name[0] < 'x' || name[0] > 'z' {
			return v, false
		}
		n, err := strconv.ParseFloat(string(value), 32)
		if err != nil {
			return v, false
		}
		switch name[0] {
		case 'x':
			v.X = float32(n)
		case 'y':
			v.Y = float32(n)
		case 'z':
			v.Z = float32(n)
		}
	}
}
