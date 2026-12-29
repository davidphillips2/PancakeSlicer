package main

import (
	"bufio"
	"encoding/binary"
	"errors"
	"fmt"
	"io"
	"mime"
	"net/http"
	"os"
	"path/filepath"
)

const (
	transferMagic  = "ORCAMT02"
	transferBlock  = 16384
	transferWindow = 1 << 18
	matchRows      = 3
)

func transferBlockSize(k int) uint64 {
	return transferBlock >> max(0, 4-k)
}

func encodeMoveTransfer(src io.Reader, dst io.Writer, flush func() error) error {
	r := bufio.NewReaderSize(src, 1<<20)
	head := make([]byte, movesHeaderMin)
	if _, err := io.ReadFull(r, head); err != nil {
		return fmt.Errorf("move stream header: %w", err)
	}
	if string(head[:8]) != "ORCAMV01" {
		return errors.New("not a move stream")
	}
	le := binary.LittleEndian
	headerSize, stride, stateStride := le.Uint32(head[8:]), int(le.Uint32(head[12:])), le.Uint32(head[16:])
	moves, states := le.Uint64(head[32:]), le.Uint32(head[40:])
	if headerSize < movesHeaderMin || stride == 0 || stride%4 != 0 || moves >= 1<<31 {
		return fmt.Errorf("move stream header (size %d, stride %d, %d moves) has no transfer form", headerSize, stride, moves)
	}
	copy(head, transferMagic)
	le.PutUint64(head[56:], transferBlock)
	if err := writeAll(dst, head); err != nil {
		return err
	}
	if _, err := io.CopyN(dst, r, int64(headerSize-movesHeaderMin)+int64(states)*int64(stateStride)); err != nil {
		return err
	}
	if err := flush(); err != nil {
		return err
	}
	words := stride / 4
	const winMask = transferWindow - 1
	diffs := make([]uint32, transferWindow*words)
	rowHash := make([]uint64, transferWindow)
	const tableBits = 17
	table := make([]int32, 1<<tableBits)
	key := func(i int) uint32 {
		h := rowHash[i&winMask]*0x9e3779b97f4a7c15 ^ rowHash[(i+1)&winMask]*0xc2b2ae3d27d4eb4f ^ rowHash[(i+2)&winMask]*0x165667b19e3779f9
		return uint32(h >> (64 - tableBits))
	}
	same := func(a, b int) bool {
		ao, bo := (a&winMask)*words, (b&winMask)*words
		x, y := diffs[ao:ao+words], diffs[bo:bo+words]
		for w := 0; w < words; w++ {
			if x[w] != y[w] {
				return false
			}
		}
		return true
	}
	rows := make([]byte, transferBlock*stride)
	out := make([]byte, 0, 8+transferBlock*(stride+12))
	prev := make([]uint32, words)
	var runs, dists, lens, literals []uint32
	for first, k := 0, 0; first < int(moves); k++ {
		n := int(min(moves-uint64(first), transferBlockSize(k)))
		if _, err := io.ReadFull(r, rows[:n*stride]); err != nil {
			return fmt.Errorf("move stream moves: %w", err)
		}
		for i := 0; i < n; i++ {
			off := ((first + i) & winMask) * words
			d := diffs[off : off+words]
			row := rows[i*stride : (i+1)*stride]
			h := uint64(14695981039346656037)
			for w := 0; w < words; w++ {
				v := le.Uint32(row[w*4:])
				dv := v - prev[w]
				d[w] = dv
				prev[w] = v
				h = (h ^ uint64(dv)) * 1099511628211
			}
			rowHash[(first+i)&winMask] = h
		}
		runs, dists, lens, literals = runs[:0], dists[:0], lens[:0], literals[:0]
		end, run, maxDist := first+n, uint32(0), transferWindow-n
		for i := first; i < end; {
			if i+matchRows <= end {
				slot := key(i)
				j := int(table[slot]) - 1
				table[slot] = int32(i + 1)
				if j >= 0 && i-j <= maxDist && same(j, i) && same(j+1, i+1) && same(j+2, i+2) {
					l := matchRows
					for i+l < end && same(j+l, i+l) {
						l++
					}
					for p := i + 1; p < i+l && p+matchRows <= end; p++ {
						table[key(p)] = int32(p + 1)
					}
					runs, dists, lens = append(runs, run), append(dists, uint32(i-j)), append(lens, uint32(l))
					run = 0
					i += l
					continue
				}
			}
			literals = append(literals, uint32(i))
			run++
			i++
		}
		m, t := len(literals), len(runs)
		need := 8 + 12*t + m*stride
		if cap(out) < need {
			out = make([]byte, need)
		} else {
			out = out[:need]
		}
		le.PutUint32(out[0:], uint32(m))
		le.PutUint32(out[4:], uint32(t))
		pos := 8
		for _, v := range runs {
			le.PutUint32(out[pos:], v)
			pos += 4
		}
		for _, v := range dists {
			le.PutUint32(out[pos:], v)
			pos += 4
		}
		for _, v := range lens {
			le.PutUint32(out[pos:], v)
			pos += 4
		}
		at := pos
		for w := 0; w < words; w++ {
			plane := out[at+w*4*m:]
			p0, p1, p2, p3 := plane[:m], plane[m:2*m], plane[2*m:3*m], plane[3*m:4*m]
			for li, idx := range literals {
				d := diffs[(int(idx)&winMask)*words+w]
				p0[li], p1[li], p2[li], p3[li] = byte(d), byte(d>>8), byte(d>>16), byte(d>>24)
			}
		}
		if err := writeAll(dst, out); err != nil {
			return err
		}
		if err := flush(); err != nil {
			return err
		}
		first += n
	}
	_, err := io.Copy(dst, r)
	return err
}

func serveMoves(w http.ResponseWriter, r *http.Request, path, wide string, st os.FileInfo) {
	w.Header().Set("Content-Type", "application/octet-stream")
	w.Header().Set("Content-Disposition", mime.FormatMediaType("attachment", map[string]string{"filename": filepath.Base(path)}))
	form := r.URL.Query().Get("form")
	if form == "plain" {
		w.Header().Set("Cache-Control", "no-store")
		http.ServeFile(w, r, path)
		return
	}
	if form == movePackForm {
		if ws, err := os.Stat(wide); err == nil && movePackable(wide, ws, movePackSuffix) {
			serveResumable(w, r, wide, ws, movePackSuffix, `"mp2-%x-%x"`, encodeMovePack)
			return
		}
	}
	if form == movePackV1Form {
		if ws, err := os.Stat(wide); err == nil && movePackable(wide, ws, movePackV1Suffix) {
			serveResumable(w, r, wide, ws, movePackV1Suffix, `"mp1-%x-%x"`, encodeMovePackV1)
			return
		}
	}
	if r.URL.Query().Get("raw") == "1" {
		serveResumable(w, r, path, st, ".mt2.gz", `"mt2z-%x-%x"`, gzipped(encodeMoveTransfer))
		return
	}
	serveGzipped(w, r, path, st, ".mt2.gz", `"mt2-%x-%x"`, encodeMoveTransfer)
}

func movePackable(path string, st os.FileInfo, suffix string) bool {
	if liveSidecar(path+suffix, st) {
		return true
	}
	if c, err := os.Stat(path + suffix); err == nil && !c.ModTime().Before(st.ModTime()) {
		return true
	}
	return packable(path) == nil
}
