package main

import (
	"bufio"
	"encoding/binary"
	"errors"
	"fmt"
	"io"
	"math"
	"math/bits"
	"os"
	"runtime"
	"sync"
	"sync/atomic"
)

const (
	movePackBlock   = 16384
	movePackHistory = 1 << 16
	noClearance     = -1 << 30

	planCurve   = 1
	planScaled  = 2
	planReverse = 4
	planCorner  = 8
	planSmooth  = 16

	beadCorner = 0.21460183660255172
	startArea  = 2.405281875
)

type moveRow struct {
	line, flags, layer, state uint32
	feed, width, height, mm3  uint32
	x, y, z, de, v            int
	inner, twin, near         int
	time                      float64
	at                        [2][3]float64
	cruise                    float64
	clear                     [3]int
}

type packPlan struct {
	speed, accel, length, safe float64
	cruise, smooth             float64
	x, y, z, e                 float64
	jerk                       [3]float64
}

type packRecent struct {
	v [63]uint32
	n int
}

func (r *packRecent) take(v uint32) int {
	k := 0
	for k < r.n && r.v[k] != v {
		k++
	}
	code := k
	if k == r.n {
		code = 63
		if r.n < 63 {
			r.n++
		} else {
			k = 62
		}
	}
	copy(r.v[1:k+1], r.v[:k])
	r.v[0] = v
	return code
}

type packPick struct{ cost [13]int }

func (p *packPick) best(n int) (int, int) {
	b := 0
	for k := 1; k < n; k++ {
		if p.cost[k] < p.cost[b] {
			b = k
		}
	}
	return b, min(p.cost[b]>>7, 15)
}

func (p *packPick) learn(k, miss int) {
	p.cost[k] += (bits.Len32(uint32(miss))<<7 - p.cost[k]) >> 2
}

type rangeCoder struct {
	out   []byte
	low   uint64
	width uint32
	cache byte
	carry int
}

func (m *rangeCoder) start() {
	m.restart(m.out)
}

func (m *rangeCoder) restart(out []byte) {
	if cap(out) < 1<<18 {
		out = make([]byte, 11, 1<<18)
	} else {
		out = out[:11]
	}
	m.out, m.low, m.width, m.cache, m.carry = out, 0, math.MaxUint32, 0, 1
}

func (m *rangeCoder) shift() {
	if m.low < 0xff000000 || m.low > math.MaxUint32 {
		over := byte(m.low >> 32)
		for ; m.carry > 0; m.carry-- {
			m.out = append(m.out, m.cache+over)
			m.cache = 0xff
		}
		m.cache = byte(m.low >> 24)
	}
	m.carry++
	m.low = m.low & 0xffffff << 8
}

func (m *rangeCoder) renorm() {
	for m.width < 1<<24 {
		m.width <<= 8
		m.shift()
	}
}

func (m *rangeCoder) raw(n int, v uint32) {
	if n > 12 {
		m.raw(n-12, v>>12)
		n = 12
		v &= 4095
	}
	if n == 0 {
		return
	}
	m.width >>= n
	m.low += uint64(m.width) * uint64(v)
	if m.width < 1<<24 {
		m.renorm()
	}
}

func (m *rangeCoder) finish() []byte {
	for i := 0; i < 5; i++ {
		m.shift()
	}
	return m.out[12:]
}

func (m *rangeCoder) frame(a, b int) []byte {
	body := m.finish()
	le := binary.LittleEndian
	le.PutUint32(m.out[0:], uint32(a))
	le.PutUint32(m.out[4:], uint32(b))
	le.PutUint32(m.out[8:], uint32(len(body)))
	return m.out
}

func round(x float64) int { return int(math.Floor(float64(x) + 0.5)) }

func float(v uint32) float64 { return float64(math.Float32frombits(v)) }

func abs(v int) int {
	if v < 0 {
		return -v
	}
	return v
}

func one(b bool) int {
	if b {
		return 1
	}
	return 0
}

func length(x, y, z float64) float64 {
	return math.Sqrt(float64(x*x) + float64(y*y) + float64(z*z))
}

func packHash(a, b int) uint32 {
	return (uint32(a)*0x9e3779b1 ^ uint32(b)*0x85ebca77) >> 14
}

func packWhole(v uint32, scale, unit float64) (int, bool) {
	x := math.Floor(float64(float(v)/unit*scale) + 0.5)
	if !(math.Abs(x) < 1<<29) {
		return 0, false
	}
	return int(x), math.Float32bits(float32(x/scale*unit)) == v
}

func packNear(v uint32, scale, unit float64) uint32 {
	if n, whole := packWhole(v, scale, unit); !whole && n != 0 {
		return math.Float32bits(float32(float64(n) / scale * unit))
	}
	return v
}

type planReach struct{ jx, jz, je, zAccel float64 }

type movePlanner struct {
	planReach
	mode           int
	defs           [][8]uint32
	eased          bool
	smooth         float64
	lastX, lastY   float64
	v              int
	plans          []packPlan
	limits, energy []float64
}

func newMovePlanner(mode int, defs [][8]uint32) movePlanner {
	return movePlanner{
		planReach: planReach{jx: 9, zAccel: 1e9}, mode: mode, defs: defs, smooth: 0.5,
		plans: make([]packPlan, movePackBlock), limits: make([]float64, movePackBlock), energy: make([]float64, movePackBlock),
	}
}

func (m *movePlanner) plan(rows []moveRow, fx, fy, fz int) {
	m.plans, m.limits = m.plans[:len(rows)], m.limits[:len(rows)]
	for i := range rows {
		r, p := &rows[i], &m.plans[i]
		dx, dy, dz := float64(r.x-fx), float64(r.y-fy), float64(r.z-fz)
		fx, fy, fz = r.x, r.y, r.z
		def := &m.defs[r.state]
		accel, jerk := float(def[3]), float(def[4])
		*p = packPlan{speed: float(r.feed), accel: accel}
		l := length(dx, dy, dz) / 1000
		if l > 0 {
			p.length, p.x, p.y, p.z = l, dx/1000/l, dy/1000/l, dz/1000/l
			p.e = float64(r.de) / 1e5 / l
		} else if r.de != 0 && r.flags&127 != 3 {
			p.length, p.e = math.Abs(float64(r.de))/1e5, 1
			if r.de < 0 {
				p.e = -1
			}
		}
		if !(p.speed > 0 && accel > 0 && jerk >= 0) {
			p.length = 0
		}
		if p.length == 0 {
			continue
		}
		if m.mode&planCurve != 0 {
			flat, was := length(p.x, p.y, 0), length(m.lastX, m.lastY, 0)
			if flat > 0 && was > 0 {
				ex, ey := p.x/flat-m.lastX/was, p.y/flat-m.lastY/was
				if turn := length(ex, ey, 0); turn < 0.5 && turn > 1e-5 {
					p.speed = min(p.speed, math.Sqrt(accel*l*flat/turn))
				}
			}
		}
		if l == 0 {
			m.je = jerk
		} else if dx != 0 || dy != 0 {
			m.jx = jerk
		} else {
			m.jz = jerk
		}
		if dz != 0 {
			p.accel = min(accel, m.zAccel/math.Abs(p.z))
		}
		p.jerk = [3]float64{m.jx, m.jz, m.je}
		p.speed = float64(max(round(p.speed*100), 1)) / 100
		if m.mode&planCorner == 0 {
			p.safe = p.speed
			for k, u := range [4]float64{p.x, p.y, p.z, p.e} {
				limit := p.jerk[max(k-1, 0)]
				if u = math.Abs(u); u*p.speed > limit {
					if m.mode&planScaled != 0 {
						limit /= u
					}
					p.safe = min(p.safe, limit)
				}
			}
		}
		p.cruise, p.smooth = p.speed, min(p.accel, accel*m.smooth)
		m.lastX, m.lastY = p.x, p.y
	}
	next := -1
	for i := len(rows) - 1; i >= 0; i-- {
		p := &m.plans[i]
		if p.length == 0 {
			continue
		}
		if next < 0 {
			m.limits[i] = p.safe
		} else {
			m.limits[i] = m.junction(p, &m.plans[next])
		}
		next = i
	}
	if m.eased {
		m.smoothCruise()
	}
	next = -1
	for i := len(rows) - 1; i >= 0; i-- {
		if m.plans[i].length == 0 {
			continue
		}
		if next >= 0 {
			q := &m.plans[next]
			m.limits[i] = min(m.limits[i], math.Sqrt(float64(m.limits[next]*m.limits[next])+float64(2*q.accel*q.length)))
		}
		next = i
	}
}

func (m *movePlanner) smoothCruise() {
	at, from := m.energy[:len(m.plans)], float64(float64(m.v)/100*float64(m.v)/100)
	was := from
	for i := range m.plans {
		if p := &m.plans[i]; p.length > 0 {
			was = min(float64(m.limits[i]*m.limits[i]), was+float64(2*p.length*p.smooth))
			at[i] = was
		}
	}
	last := 0.0
	for i := len(m.plans) - 1; i >= 0; i-- {
		p := &m.plans[i]
		if p.length == 0 {
			continue
		}
		at[i] = min(at[i], last)
		last = at[i] + float64(2*p.length*p.smooth)
	}
	for i := range m.plans {
		if p := &m.plans[i]; p.length > 0 {
			p.cruise = min(p.cruise, math.Sqrt(float64(0.5*(from+at[i]))+float64(p.length*p.smooth)))
			from = at[i]
		}
	}
}

func (m *movePlanner) junction(p, q *packPlan) float64 {
	if m.mode&planCorner != 0 {
		return packCorner(p, q)
	}
	v, keep := min(p.speed, q.speed), 1.0
	pull := func(from, to, limit float64) {
		a, b := float64(v*from), float64(q.speed*to)
		jump := math.Abs(b - a)
		if m.mode&planReverse != 0 && a*b < 0 {
			jump = max(math.Abs(a), math.Abs(b))
		}
		if jump*keep > limit {
			keep *= limit / (jump * keep)
		}
	}
	pull(p.x, q.x, q.jerk[0])
	pull(p.y, q.y, q.jerk[0])
	pull(p.z, q.z, q.jerk[1])
	pull(p.e, q.e, q.jerk[2])
	v *= keep
	if p.safe > v*0.99 && q.safe > v*0.99 {
		v = q.safe
	}
	return v
}

func packCorner(p, q *packPlan) float64 {
	np, nq := 1.0, 1.0
	if p.x != 0 || p.y != 0 || p.z != 0 {
		np = math.Sqrt(1 + float64(p.e*p.e))
	}
	if q.x != 0 || q.y != 0 || q.z != 0 {
		nq = math.Sqrt(1 + float64(q.e*q.e))
	}
	turn := -(float64(p.x*q.x) + float64(p.y*q.y) + float64(p.z*q.z) + float64(p.e*q.e)) / (np * nq)
	if turn > 0.999999 {
		return 0
	}
	turn = max(turn, -0.999999)
	s, c := math.Sqrt(0.5*(1-turn)), math.Sqrt(0.5*(1+turn))
	quarter := 0.25 * s / c
	v := q.jerk[0] * q.jerk[0] * 0.41421356237309515 / q.accel * min(p.accel, q.accel) * s / (1 - s)
	v = min(v, 2*q.length*q.accel*quarter, 2*p.length*p.accel*quarter, q.speed*q.speed, p.speed*p.speed)
	if e := math.Abs(q.e - p.e); e > 0 {
		v = min(v, 1/(e*e))
	}
	return math.Sqrt(v)
}

func packMotion(p *packPlan, v0, v1, top float64, moving bool) (at [2]float64, n int, time float64) {
	up, down := (float64(top*top)-float64(v0*v0))/(2*p.accel), (float64(top*top)-float64(v1*v1))/(2*p.accel)
	time = (top-v0)/p.accel + (top-v1)/p.accel + max(0, p.length-up-down)/top
	if !moving {
		return
	}
	if up > 1e-4 && up < p.length-1e-4 {
		at[n] = up
		n++
	}
	if down > 1e-4 && p.length-down > min(up, p.length)+1e-4 {
		at[n] = p.length - down
		n++
	}
	return
}

func (p *packPlan) top(v0, v1 float64) float64 {
	top := max(v0, v1, min(p.cruise, math.Sqrt(float64(p.accel*p.length)+(float64(v0*v0)+float64(v1*v1))/2)))
	if top <= 0 {
		return 0.01
	}
	return top
}

func (m *movePlanner) lift(p *packPlan, v0, v1, top float64) {
	if p.x == 0 && p.y == 0 && p.z != 0 && top > v0+1 && top > v1+1 && top < p.speed-1 {
		if a := round((float64(top*top)-(float64(v0*v0)+float64(v1*v1))/2)/p.length/10) * 10; a > 0 {
			m.zAccel = float64(a)
		}
	}
}

func (r *moveRow) along(p *packPlan, j int) float64 {
	at := &r.at[j]
	return p.length - (float64((float64(r.x)/1000-at[0])*p.x) + float64((float64(r.y)/1000-at[1])*p.y) + float64((float64(r.z)/1000-at[2])*p.z))
}

func (r *moveRow) fits(p *packPlan, at [2]float64, n int) bool {
	if n != r.inner {
		return false
	}
	for j := 0; j < n; j++ {
		left, was := p.length-at[j], &r.at[j]
		ex := float64(r.x)/1000 - float64(left*p.x) - was[0]
		ey := float64(r.y)/1000 - float64(left*p.y) - was[1]
		ez := float64(r.z)/1000 - float64(left*p.z) - was[2]
		if float64(ex*ex)+float64(ey*ey)+float64(ez*ez) > 36e-6 {
			return false
		}
	}
	return true
}

type packGrid struct {
	scale, unit [3]float64
	clear       float64
}

type moveSource struct {
	r        *bufio.Reader
	head     []byte
	moves    int
	layers   int
	meta     int
	defs     [][8]uint32
	stateIDs []uint32
	buf      []byte
	have     int
	left     int
	grid     packGrid
	nearRaw  [3]uint32
	nearVal  [3]uint32
	nearInit [3]bool
}

func openMoveSource(src io.Reader, grid packGrid) (*moveSource, error) {
	s := &moveSource{grid: grid, r: bufio.NewReaderSize(src, 1<<20), head: make([]byte, movesHeaderMin)}
	if _, err := io.ReadFull(s.r, s.head); err != nil {
		return nil, fmt.Errorf("move stream header: %w", err)
	}
	le := binary.LittleEndian
	if string(s.head[:8]) != "ORCAMV01" || le.Uint32(s.head[8:]) != movesHeaderMin || le.Uint32(s.head[12:]) != extMoveStride ||
		le.Uint32(s.head[16:]) != 32 || le.Uint32(s.head[20:]) != 16 || le.Uint32(s.head[28:]) != 1 || le.Uint64(s.head[32:]) >= 1<<29 {
		return nil, errUnpackable
	}
	s.moves, s.layers, s.meta = int(le.Uint64(s.head[32:])), int(le.Uint32(s.head[44:])), int(le.Uint64(s.head[48:]))
	s.left = s.moves
	table := make([]byte, 32*int(le.Uint32(s.head[40:])))
	if _, err := io.ReadFull(s.r, table); err != nil {
		return nil, fmt.Errorf("move stream states: %w", err)
	}
	ids := map[[8]uint32]uint32{}
	for ; len(table) > 0; table = table[32:] {
		var d [8]uint32
		for k := range d {
			d[k] = le.Uint32(table[k*4:])
		}
		d[1] = math.Float32bits(float32(math.Floor(float(d[1])*100+0.5) / 100))
		id, ok := ids[d]
		if !ok {
			id = uint32(len(s.defs))
			ids[d] = id
			s.defs = append(s.defs, d)
		}
		s.stateIDs = append(s.stateIDs, id)
	}
	if len(s.defs) == 0 {
		return nil, errUnpackable
	}
	s.buf = make([]byte, movePackBlock*extMoveStride)
	return s, nil
}

var errUnpackable = errors.New("move stream has no packed form")

func (s *moveSource) near(idx int, raw uint32) uint32 {
	if s.nearInit[idx] && raw == s.nearRaw[idx] {
		return s.nearVal[idx]
	}
	v := packNear(raw, s.grid.scale[idx], s.grid.unit[idx])
	s.nearRaw[idx], s.nearVal[idx], s.nearInit[idx] = raw, v, true
	return v
}

func (s *moveSource) block(rows []moveRow, size int) ([]moveRow, int, error) {
	n := min(size-s.have, s.left)
	if _, err := io.ReadFull(s.r, s.buf[s.have*extMoveStride:(s.have+n)*extMoveStride]); err != nil {
		return nil, 0, fmt.Errorf("move stream moves: %w", err)
	}
	s.left -= n
	n += s.have
	le := binary.LittleEndian
	buf := s.buf
	stateIDs := s.stateIDs
	nStates := uint32(len(stateIDs))
	rows = rows[:0]
	i := 0
	for i < n {
		k := i
		for k < n && k-i < 3 && le.Uint32(buf[k*extMoveStride+4:])&0x80 != 0 {
			k++
		}
		if k == n && s.left > 0 && i > 0 {
			break
		}
		if k != i {
			if k == n || k-i > 2 {
				k = i
			} else {
				kf := le.Uint32(buf[k*extMoveStride+4:]) & 0x7f
				if kf < 8 || kf > 10 || !s.inside(i, k) {
					k = i
				}
			}
		}
		ko := k * extMoveStride
		id := le.Uint32(buf[ko+48:])
		if id >= nStates {
			id = 0
		}
		rows = append(rows, moveRow{
			line:   le.Uint32(buf[ko:]),
			flags:  le.Uint32(buf[ko+4:]),
			layer:  le.Uint32(buf[ko+44:]),
			state:  stateIDs[id],
			feed:   s.near(0, le.Uint32(buf[ko+24:])),
			width:  s.near(1, le.Uint32(buf[ko+28:])),
			height: s.near(2, le.Uint32(buf[ko+32:])),
			mm3:    le.Uint32(buf[ko+36:]),
			x:      round(float(le.Uint32(buf[ko+8:])) * 1000),
			y:      round(float(le.Uint32(buf[ko+12:])) * 1000),
			z:      round(float(le.Uint32(buf[ko+16:])) * 1000),
			de:     round(float(le.Uint32(buf[ko+20:])) * 1e5),
			v:      round(float(le.Uint32(buf[ko+52:])) * 100),
			time:   float(le.Uint32(buf[ko+40:])),
			inner:  k - i,
			cruise: float(le.Uint32(buf[i*extMoveStride+52:])),
		})
		r := &rows[len(rows)-1]
		for j := i; j <= k; j++ {
			jo := j * extMoveStride
			if cv := float(le.Uint32(buf[jo+56:])); cv == cv {
				r.clear[j-i] = round(cv * s.grid.clear)
			} else {
				r.clear[j-i] = noClearance
			}
			if j < k {
				r.at[j-i] = [3]float64{float(le.Uint32(buf[jo+8:])), float(le.Uint32(buf[jo+12:])), float(le.Uint32(buf[jo+16:]))}
			}
		}
		i = k + 1
	}
	s.have = copy(buf, buf[i*extMoveStride:n*extMoveStride]) / extMoveStride
	return rows, i, nil
}

func (s *moveSource) inside(i, k int) bool {
	if k == i {
		return true
	}
	le := binary.LittleEndian
	buf := s.buf
	ko := k * extMoveStride
	if !(float(le.Uint32(buf[ko+24:])) > 0) || float(le.Uint32(buf[ko+52:])) < 0 {
		return false
	}
	nStates := uint32(len(s.stateIDs))
	ks := le.Uint32(buf[ko+48:])
	var kid uint32
	if ks < nStates {
		kid = s.stateIDs[ks]
	}
	k0, k1, k6, k9, k11 := le.Uint32(buf[ko:]), le.Uint32(buf[ko+4:])|0x80, le.Uint32(buf[ko+24:]), le.Uint32(buf[ko+36:]), le.Uint32(buf[ko+44:])
	i13 := le.Uint32(buf[i*extMoveStride+52:])
	for j := i; j < k; j++ {
		jo := j * extMoveStride
		js := le.Uint32(buf[jo+48:])
		var jid uint32
		if js < nStates {
			jid = s.stateIDs[js]
		}
		if le.Uint32(buf[jo+4:]) != k1 || le.Uint32(buf[jo:]) != k0 || le.Uint32(buf[jo+24:]) != k6 || le.Uint32(buf[jo+36:]) != k9 ||
			le.Uint32(buf[jo+44:]) != k11 || jid != kid || float(le.Uint32(buf[jo+40:])) != 0 || le.Uint32(buf[jo+52:]) != i13 || !(float(le.Uint32(buf[jo+52:])) > 0) {
			return false
		}
	}
	return true
}

func packRecover(err *error) {
	if p := recover(); p != nil {
		*err = fmt.Errorf("encoder stopped: %v", p)
	}
}

func packable(path string) error {
	f, err := os.Open(path)
	if err != nil {
		return err
	}
	defer f.Close()
	s, err := openMoveSource(f, packGrid{})
	if err != nil {
		return err
	}
	const (
		limPos   = uint32(0x461c4000)
		limDe    = uint32(0x459c4000)
		limMm3   = uint32(0x49742400)
		limTime  = uint32(0x47435000)
		limVel   = uint32(0x47c35000)
		limClear = uint32(0x47c35000)
		expInf   = uint32(0x7f800000)
		absMask  = uint32(0x7fffffff)
	)
	checkBuf := func(b []byte) bool {
		le := binary.LittleEndian
		for len(b) >= extMoveStride {
			if le.Uint32(b[8:])&absMask >= limPos ||
				le.Uint32(b[12:])&absMask >= limPos ||
				le.Uint32(b[16:])&absMask >= limPos ||
				le.Uint32(b[20:])&absMask >= limDe ||
				le.Uint32(b[36:])&absMask >= limMm3 ||
				le.Uint32(b[40:])&absMask >= limTime ||
				le.Uint32(b[52:])&absMask >= limVel ||
				le.Uint32(b[0:]) >= 1<<29 ||
				le.Uint32(b[44:]) >= 1<<29 {
				return false
			}
			if cu := le.Uint32(b[56:]) & absMask; cu >= limClear && cu <= expInf {
				return false
			}
			b = b[extMoveStride:]
		}
		return true
	}
	workers := 1
	if s.moves > 262144 {
		workers = min(runtime.GOMAXPROCS(0), 8)
	}
	if workers == 1 {
		for n := 0; s.left > 0; s.left -= n {
			n = min(s.left, movePackBlock)
			if _, err := io.ReadFull(s.r, s.buf[:n*extMoveStride]); err != nil {
				return fmt.Errorf("move stream moves: %w", err)
			}
			if !checkBuf(s.buf[:n*extMoveStride]) {
				return errUnpackable
			}
		}
		return nil
	}
	baseOff := int64(movesHeaderMin) + int64(len(s.stateIDs))*32
	chunkMoves := (s.moves + workers - 1) / workers
	errs := make([]error, workers)
	var failed atomic.Bool
	var wg sync.WaitGroup
	for w := 0; w < workers; w++ {
		start := w * chunkMoves
		if start >= s.moves {
			break
		}
		end := min(start+chunkMoves, s.moves)
		wg.Add(1)
		go func(idx, from, to int) {
			defer wg.Done()
			buf := make([]byte, movePackBlock*extMoveStride)
			off := baseOff + int64(from)*extMoveStride
			for left := to - from; left > 0 && !failed.Load(); {
				n := min(left, movePackBlock)
				bytes := n * extMoveStride
				if _, err := f.ReadAt(buf[:bytes], off); err != nil {
					errs[idx] = fmt.Errorf("move stream moves: %w", err)
					failed.Store(true)
					return
				}
				if !checkBuf(buf[:bytes]) {
					errs[idx] = errUnpackable
					failed.Store(true)
					return
				}
				off += int64(bytes)
				left -= n
			}
		}(w, start, end)
	}
	wg.Wait()
	for _, e := range errs {
		if e != nil {
			return e
		}
	}
	return nil
}
