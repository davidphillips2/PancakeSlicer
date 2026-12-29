package main

import (
	"bufio"
	"bytes"
	"encoding/binary"
	"errors"
	"fmt"
	"hash/crc32"
	"io"
	"os"
	"path/filepath"
	"runtime"
	"strings"
	"sync"
	"sync/atomic"
	"time"

	"github.com/andybalholm/brotli"
)

const (
	packSuffix     = ".br"
	packMagic      = "PSGC"
	packWorkers    = 8
	packRow        = 12
	packFixed      = 16
	packMaxRows    = (1<<16 - packFixed) / packRow
	packDecodeMem  = 16 << 20
	packScratchLen = 64 << 10
)

var errPacked = errors.New("compressed file is damaged")

type storedInfo interface {
	Size() int64
	ModTime() time.Time
}

type storedFile interface {
	io.ReadSeekCloser
	io.ReaderAt
	storedInfo
}

type plainFile struct {
	*os.File
	storedInfo
}

func openStored(path string) (storedFile, error) {
	f, err := os.Open(path)
	if errors.Is(err, os.ErrNotExist) {
		packed, packedErr := openPacked(path + packSuffix)
		if errors.Is(packedErr, os.ErrNotExist) {
			return nil, err
		}
		if packedErr != nil {
			return nil, packedErr
		}
		return packed, nil
	}
	if err != nil {
		return nil, err
	}
	st, err := f.Stat()
	if err != nil {
		f.Close()
		return nil, err
	}
	return plainFile{f, st}, nil
}

func storedSize(path string) (int64, error) {
	f, err := openStored(path)
	if err != nil {
		return 0, err
	}
	defer f.Close()
	return f.Size(), nil
}

func plainPath(path, dir string) (string, func(), error) {
	in, err := openStored(path)
	if err != nil {
		return "", nil, err
	}
	defer in.Close()
	if _, packed := in.(*packedFile); !packed {
		return path, func() {}, nil
	}
	out, err := os.CreateTemp(dir, "*-"+filepath.Base(path))
	if err != nil {
		return "", nil, err
	}
	_, err = io.Copy(out, in)
	if err = errors.Join(err, out.Close()); err != nil {
		os.Remove(out.Name())
		return "", nil, err
	}
	return out.Name(), func() { os.Remove(out.Name()) }, nil
}

func choosePackWindow(size int64) uint {
	var win uint = 21
	switch {
	case size <= 4<<20:
		win = 19
	case size <= 24<<20:
		win = 20
	}
	for win < 24 && (size+(int64(1)<<win)-1)/(int64(1)<<win) > packMaxRows {
		win++
	}
	return win
}

type packer struct {
	enc   gcodeEncoder
	raw   []byte
	out   []byte
	sum   uint32
	lines uint32
	err   error
}

var packerPool = sync.Pool{New: func() any { return &packer{} }}

func (p *packer) pack(src io.ReaderAt, at, size int64, maxDist int) (err error) {
	defer func() {
		if r := recover(); r != nil {
			err = fmt.Errorf("compress: %v", r)
		}
	}()
	n := int(size)
	if cap(p.raw) < n {
		p.raw = make([]byte, n)
	} else {
		p.raw = p.raw[:n]
	}
	if got, err := src.ReadAt(p.raw, at); got < n {
		return err
	}
	p.sum = crc32.ChecksumIEEE(p.raw)
	p.lines = uint32(bytes.Count(p.raw, []byte{'\n'}))
	if cap(p.out) < n/3 {
		p.out = make([]byte, 0, n/3)
	} else {
		p.out = p.out[:0]
	}
	p.out = p.enc.encodeChunk(p.out, p.raw, maxDist)
	return nil
}

func packHead(win uint, rows int) []byte {
	size := packFixed + packRow*rows
	width := 1
	if size > 256 {
		width = 2
	}
	head := binary.LittleEndian.AppendUint32(nil, uint32(1|(win-17)<<1|3<<5|uint(width)<<8|uint(size-1)<<10))
	return append(head[:2+width], make([]byte, size)...)
}

func packFile(path string) error {
	in, err := os.Open(path)
	if err != nil {
		return err
	}
	defer in.Close()
	st, err := in.Stat()
	if err != nil {
		return err
	}
	tmp, err := os.CreateTemp(filepath.Dir(path), filepath.Base(path)+packSuffix+".*.tmp")
	if err != nil {
		return err
	}
	defer os.Remove(tmp.Name())
	if err = pack(tmp, in, st.Size()); err == nil {
		err = verifyPacked(tmp)
	}
	if err == nil {
		err = tmp.Sync()
	}
	if err = errors.Join(err, tmp.Close(), in.Close()); err != nil {
		return err
	}
	if err := os.Rename(tmp.Name(), path+packSuffix); err != nil {
		return err
	}
	if err := os.Remove(path); err != nil {
		return errors.Join(err, os.Remove(path+packSuffix))
	}
	return nil
}

func pack(dst io.WriterAt, src io.ReaderAt, size int64) error {
	if size <= 0 {
		return fmt.Errorf("cannot compress %d bytes", size)
	}
	win := choosePackWindow(size)
	chunk := int64(1) << win
	maxDist := int(chunk) - 16
	chunks := int((size + chunk - 1) / chunk)
	head := packHead(win, chunks)
	if chunks == 0 || len(head) > 1<<16 {
		return fmt.Errorf("cannot compress %d bytes", size)
	}
	le := binary.LittleEndian
	index := head[len(head)-packFixed-packRow*chunks:]
	copy(index, packMagic)
	le.PutUint64(index[4:], uint64(size))
	le.PutUint32(index[12:], uint32(chunk))
	at := int64(len(head))

	nWorkers := max(1, min(runtime.GOMAXPROCS(0), packWorkers, chunks))
	if nWorkers == 1 {
		p := packerPool.Get().(*packer)
		defer packerPool.Put(p)
		for i := range chunks {
			from := int64(i) * chunk
			if err := p.pack(src, from, min(chunk, size-from), maxDist); err != nil {
				return err
			}
			if _, err := dst.WriteAt(p.out, at); err != nil {
				return err
			}
			row := index[packFixed+packRow*i:]
			le.PutUint32(row, uint32(len(p.out)))
			le.PutUint32(row[4:], p.sum)
			le.PutUint32(row[8:], p.lines)
			at += int64(len(p.out))
		}
	} else {
		type slot struct {
			p      *packer
			done   chan struct{}
			active bool
		}
		slots := make([]slot, nWorkers)
		for i := range slots {
			slots[i] = slot{p: packerPool.Get().(*packer), done: make(chan struct{}, 1)}
		}
		defer func() {
			for i := range slots {
				if slots[i].active {
					<-slots[i].done
				}
				packerPool.Put(slots[i].p)
			}
		}()
		dispatch := func(s *slot, idx int) {
			s.active = true
			go func() {
				from := int64(idx) * chunk
				s.p.err = s.p.pack(src, from, min(chunk, size-from), maxDist)
				s.done <- struct{}{}
			}()
		}
		for i := range nWorkers {
			dispatch(&slots[i], i)
		}
		var firstErr error
		for i := range chunks {
			s := &slots[i%nWorkers]
			<-s.done
			s.active = false
			if firstErr == nil {
				if s.p.err != nil {
					firstErr = s.p.err
				} else if _, err := dst.WriteAt(s.p.out, at); err != nil {
					firstErr = err
				} else {
					row := index[packFixed+packRow*i:]
					le.PutUint32(row, uint32(len(s.p.out)))
					le.PutUint32(row[4:], s.p.sum)
					le.PutUint32(row[8:], s.p.lines)
					at += int64(len(s.p.out))
				}
			}
			if next := i + nWorkers; next < chunks && firstErr == nil {
				dispatch(s, next)
			}
		}
		if firstErr != nil {
			return firstErr
		}
	}

	if _, err := dst.WriteAt([]byte{3}, at); err != nil {
		return err
	}
	_, err := dst.WriteAt(head, 0)
	return err
}

type packedFile struct {
	f           *os.File
	path        string
	size, chunk int64
	wire        int64
	start       string
	starts      []int64
	sums        []uint32
	lines       []int
	modified    time.Time
	at          int64

	mu     sync.Mutex
	stream *brotli.Reader
	next   int64
	sum    uint32
}

func openPacked(path string) (*packedFile, error) {
	f, err := os.Open(path)
	if err != nil {
		return nil, err
	}
	p, err := readPacked(f)
	if err != nil {
		f.Close()
		return nil, err
	}
	p.path = path
	return p, nil
}

var (
	packStreams = sync.Pool{New: func() any { return brotli.NewReader(nil) }}
	packBufPool = sync.Pool{New: func() any { b := make([]byte, packScratchLen); return &b }}
)

func verifyPacked(f *os.File) error {
	p, err := readPacked(f)
	if err != nil {
		return err
	}
	defer p.release()
	nChunks := len(p.starts) - 1
	nWorkers := max(1, min(runtime.GOMAXPROCS(0), packWorkers, nChunks))
	if nWorkers == 1 {
		for k := range nChunks {
			if err := p.verifyChunk(k); err != nil {
				return err
			}
		}
		return nil
	}
	var next atomic.Int64
	var firstErr atomic.Value
	var wg sync.WaitGroup
	for range nWorkers {
		wg.Add(1)
		go func() {
			defer wg.Done()
			for {
				if firstErr.Load() != nil {
					return
				}
				k := int(next.Add(1) - 1)
				if k >= nChunks {
					return
				}
				if err := p.verifyChunk(k); err != nil {
					firstErr.CompareAndSwap(nil, err)
					return
				}
			}
		}()
	}
	wg.Wait()
	if err, _ := firstErr.Load().(error); err != nil {
		return err
	}
	return nil
}

func readPacked(f *os.File) (*packedFile, error) {
	p := &packedFile{f: f}
	if err := p.readIndex(); err != nil {
		return nil, err
	}
	p.stream = packStreams.Get().(*brotli.Reader)
	return p, nil
}

func (p *packedFile) release() {
	p.mu.Lock()
	defer p.mu.Unlock()
	if p.stream != nil {
		packStreams.Put(p.stream)
		p.stream = nil
	}
}

func (p *packedFile) readIndex() error {
	st, err := p.f.Stat()
	if err != nil {
		return err
	}
	p.wire, p.modified = st.Size(), st.ModTime()
	le := binary.LittleEndian
	var stack [512]byte
	probe := stack[:min(int64(len(stack)), p.wire)]
	if len(probe) < 4 {
		return errPacked
	}
	if _, err := p.f.ReadAt(probe, 0); err != nil {
		return errPacked
	}
	v := le.Uint32(probe[:4])
	width := int(v >> 8 & 3)
	size := int(v>>10&(1<<(8*width)-1)) + 1
	if v&0xf1 != 1|3<<5 || width < 1 || width > 2 || size < packFixed+packRow || (size-packFixed)%packRow != 0 {
		return errPacked
	}
	p.start = string([]byte{probe[0], 0})
	var index []byte
	headEnd := 2 + width + size
	if headEnd <= len(probe) {
		index = probe[2+width : headEnd]
	} else {
		index = make([]byte, size)
		if _, err := p.f.ReadAt(index, int64(2+width)); err != nil {
			return errPacked
		}
	}
	rows := (size - packFixed) / packRow
	p.size, p.chunk = int64(le.Uint64(index[4:])), int64(le.Uint32(index[12:]))
	if string(index[:4]) != packMagic || p.chunk < 1 || p.size <= p.chunk*int64(rows-1) || p.size > p.chunk*int64(rows) {
		return errPacked
	}
	at := int64(headEnd)
	p.starts = make([]int64, 0, rows+1)
	p.sums = make([]uint32, 0, rows)
	p.lines = make([]int, 0, rows+1)
	p.starts, p.lines = append(p.starts, at), append(p.lines, 0)
	for row := index[packFixed:]; len(row) > 0; row = row[packRow:] {
		at += int64(le.Uint32(row))
		p.starts, p.sums = append(p.starts, at), append(p.sums, le.Uint32(row[4:]))
		p.lines = append(p.lines, p.lines[len(p.lines)-1]+int(le.Uint32(row[8:])))
	}
	if at+1 != st.Size() {
		return errPacked
	}
	return nil
}

func (p *packedFile) Size() int64        { return p.size }
func (p *packedFile) ModTime() time.Time { return p.modified }

func (p *packedFile) Close() error {
	p.release()
	return p.f.Close()
}

func (p *packedFile) chunkLen(k int) int {
	from := int64(k) * p.chunk
	return int(min(p.chunk, p.size-from))
}

func (p *packedFile) verifyChunk(k int) error {
	want := p.chunkLen(k)
	r := packStreams.Get().(*brotli.Reader)
	defer packStreams.Put(r)
	bufp := packBufPool.Get().(*[]byte)
	defer packBufPool.Put(bufp)
	buf := *bufp
	r.Reset(io.MultiReader(strings.NewReader(p.start), io.NewSectionReader(p.f, p.starts[k], p.starts[k+1]-p.starts[k])))
	var sum uint32
	rem := want
	for rem > 0 {
		n, err := r.Read(buf[:min(len(buf), rem)])
		if n > 0 {
			sum = crc32.Update(sum, crc32.IEEETable, buf[:n])
			rem -= n
		}
		if err != nil {
			if rem == 0 && err == io.EOF {
				break
			}
			return errPacked
		}
	}
	if sum != p.sums[k] {
		return errPacked
	}
	return nil
}

func (p *packedFile) decodeChunk(k int, dst []byte) ([]byte, error) {
	want := p.chunkLen(k)
	if cap(dst) < want {
		dst = make([]byte, want)
	} else {
		dst = dst[:want]
	}
	r := packStreams.Get().(*brotli.Reader)
	defer packStreams.Put(r)
	r.Reset(io.MultiReader(strings.NewReader(p.start), io.NewSectionReader(p.f, p.starts[k], p.starts[k+1]-p.starts[k])))
	if _, err := io.ReadFull(r, dst); err != nil {
		return nil, errPacked
	}
	if crc32.ChecksumIEEE(dst) != p.sums[k] {
		return nil, errPacked
	}
	return dst, nil
}

func (p *packedFile) decode(b []byte) (int, error) {
	k := p.next / p.chunk
	if p.next%p.chunk == 0 {
		p.sum = 0
		p.stream.Reset(io.MultiReader(strings.NewReader(p.start), io.NewSectionReader(p.f, p.starts[k], p.starts[k+1]-p.starts[k])))
	}
	end := min((k+1)*p.chunk, p.size)
	n, err := p.stream.Read(b[:min(int64(len(b)), end-p.next)])
	p.sum = crc32.Update(p.sum, crc32.IEEETable, b[:n])
	p.next += int64(n)
	if p.next == end && p.sum != p.sums[k] || n == 0 && err != nil {
		p.next = k * p.chunk
		return 0, errPacked
	}
	return n, nil
}

func (p *packedFile) ReadAt(b []byte, off int64) (int, error) {
	if off < 0 {
		return 0, os.ErrInvalid
	}
	p.mu.Lock()
	defer p.mu.Unlock()
	if p.stream == nil {
		return 0, os.ErrClosed
	}
	if off >= p.size {
		return 0, io.EOF
	}
	if start := off / p.chunk * p.chunk; off < p.next || start > p.next {
		p.next = start
	}
	if p.next < off {
		bufp := packBufPool.Get().(*[]byte)
		skip := *bufp
		for p.next < off {
			if _, err := p.decode(skip[:min(int64(len(skip)), off-p.next)]); err != nil {
				packBufPool.Put(bufp)
				return 0, err
			}
		}
		packBufPool.Put(bufp)
	}
	n := 0
	for n < len(b) && p.next < p.size {
		k, err := p.decode(b[n:])
		if n += k; err != nil {
			return n, err
		}
	}
	if n < len(b) {
		return n, io.EOF
	}
	return n, nil
}

func (p *packedFile) WriteTo(w io.Writer) (int64, error) {
	if p.at >= p.size {
		return 0, nil
	}
	nChunks := len(p.starts) - 1
	if p.at != 0 || nChunks <= 1 {
		bufp := packBufPool.Get().(*[]byte)
		defer packBufPool.Put(bufp)
		buf := *bufp
		var total int64
		for p.at < p.size {
			n, err := p.Read(buf)
			if n > 0 {
				nw, werr := w.Write(buf[:n])
				total += int64(nw)
				if werr != nil {
					return total, werr
				}
			}
			if err == io.EOF {
				break
			}
			if err != nil {
				return total, err
			}
		}
		return total, nil
	}
	maxInFlight := max(1, packDecodeMem/int(p.chunk))
	nWorkers := max(1, min(runtime.GOMAXPROCS(0), packWorkers, nChunks, maxInFlight))
	if nWorkers == 1 {
		var total int64
		var buf []byte
		for k := range nChunks {
			var err error
			buf, err = p.decodeChunk(k, buf)
			if err != nil {
				return total, err
			}
			nw, werr := w.Write(buf)
			total += int64(nw)
			p.at += int64(nw)
			if werr != nil {
				return total, werr
			}
		}
		return total, nil
	}
	type decSlot struct {
		buf    []byte
		err    error
		done   chan struct{}
		active bool
	}
	slots := make([]decSlot, nWorkers)
	for i := range slots {
		slots[i].done = make(chan struct{}, 1)
	}
	defer func() {
		for i := range slots {
			if slots[i].active {
				<-slots[i].done
			}
		}
	}()
	dispatch := func(s *decSlot, k int) {
		s.active = true
		go func() {
			s.buf, s.err = p.decodeChunk(k, s.buf)
			s.done <- struct{}{}
		}()
	}
	for k := range nWorkers {
		dispatch(&slots[k], k)
	}
	var total int64
	var firstErr error
	for k := range nChunks {
		s := &slots[k%nWorkers]
		<-s.done
		s.active = false
		if firstErr == nil {
			if s.err != nil {
				firstErr = s.err
			} else {
				nw, werr := w.Write(s.buf)
				total += int64(nw)
				p.at += int64(nw)
				if werr != nil {
					firstErr = werr
				}
			}
		}
		if next := k + nWorkers; next < nChunks && firstErr == nil {
			dispatch(s, next)
		}
	}
	return total, firstErr
}

func (p *packedFile) Read(b []byte) (int, error) {
	n, err := p.ReadAt(b, p.at)
	p.at += int64(n)
	return n, err
}

func (p *packedFile) Seek(offset int64, whence int) (int64, error) {
	switch whence {
	case io.SeekCurrent:
		offset += p.at
	case io.SeekEnd:
		offset += p.size
	}
	if offset < 0 {
		return 0, os.ErrInvalid
	}
	p.at = offset
	return offset, nil
}

func (p *packedFile) fromLine(line int) (io.Reader, error) {
	k := 0
	for p.lines[k+1] < line {
		k++
	}
	r := bufio.NewReaderSize(io.NewSectionReader(p, int64(k)*p.chunk, p.size-int64(k)*p.chunk), 64<<10)
	for skip := line - p.lines[k]; skip > 0; {
		switch _, err := r.ReadSlice('\n'); err {
		case nil:
			skip--
		case bufio.ErrBufferFull:
		default:
			return nil, err
		}
	}
	return r, nil
}
