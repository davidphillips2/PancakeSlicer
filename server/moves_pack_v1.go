package main

import (
	"encoding/binary"
	"errors"
	"fmt"
	"io"
	"math"
	"math/bits"
	"sync"
)

const (
	movePackV1Magic  = "ORCAMP01"
	movePackV1Form   = "mp1"
	movePackV1Suffix = ".mp1"
	packNumV1        = 160
	feedUnit         = 0.01666666753590107
)

var packGridV1 = packGrid{scale: [3]float64{1000, 1e5, 1e5}, unit: [3]float64{feedUnit, 1, 1}, clear: 500}

var planModesV1 = []int{planCurve | planScaled, planCurve, planScaled | planReverse, planCorner, planCorner | planCurve}

type moveCoderV1 struct {
	rangeCoder
	probs []uint32
}

type packPastV1 struct {
	x, y, z, de              int32
	flags, feed, width       uint32
	height, line, mm3, _, __ uint32
}

type movePackerV1 struct {
	moveCoderV1
	ctx struct {
		match, flags, tool, major, minor, z, layer, line               int
		stateSame, stateKey, stateNew, stateRecent, defSame, defRecent int
		defWhole, defNum                                               int
		valueSame, valueRecent, valueWhole, valueNum                   int
		capped, capNum                                                 int
		deMatch, de, wipe, retract, retractNum                         int
		flow, flowSkew, flowKept, flowRecent                           int
		layerID, layerFirst, layerWhole, layerZ, meta                  int
	}

	defs     [][8]uint32
	stateIDs []int32
	states   int

	rows                     int
	past                     []packPastV1
	sequences, corners       []int32
	match, matched, trail    int
	near                     [3]int
	prev                     moveRow
	before                   uint32
	d                        [4][3]int
	lastZ                    int
	xyPick                   [16]packPick
	minorPick                [16]packPick
	zPick                    [32]packPick
	flagsRecent, stateRecent packRecent
	defRecent                [8]packRecent
	valueRecent              [3]packRecent
	retractRecent            packRecent
	flowRecent               packRecent
	keyed                    [4][]uint32
	caps                     [2]float64
	flow                     [32]float64
	area                     float64
}

type moveTimerV1 struct {
	moveCoderV1
	movePlanner
	ctx struct {
		speed, idle, kind, cruise, placed, inner, place, time int
		clearSame, clearNone, clearNum                        int
	}

	rows             int
	hv               []uint32
	twinPick         packPick
	late             float64
	clear, lastClear int
	missed           int
}

func (m *moveCoderV1) contexts(lay func(at func(size int) int)) {
	n := 0
	lay(func(size int) int {
		n += size
		return n - size
	})
	m.probs = make([]uint32, n)
	for i := range m.probs {
		m.probs[i] = 32768 << 4
	}
	m.start()
}

func newMovePackerV1(defs [][8]uint32) *movePackerV1 {
	m := &movePackerV1{defs: defs, stateIDs: make([]int32, len(defs)), match: -1, area: startArea}
	for i := range m.stateIDs {
		m.stateIDs[i] = -1
	}
	m.contexts(func(at func(size int) int) {
		c := &m.ctx
		c.match = at(64)
		c.flags, c.tool = at(256*64), at(16)
		c.major = at(9 * 16 * packNumV1)
		c.minor = at(5 * 32 * packNumV1)
		c.z = at(64 * packNumV1)
		c.layer = at(2 * packNumV1)
		c.line = at(16 * 64 * packNumV1)
		c.stateSame, c.stateKey, c.stateNew = at(64), at(2), at(2)
		c.stateRecent = at(64)
		c.defSame, c.defRecent, c.defWhole, c.defNum = at(8), at(8*64), at(8), at(8*packNumV1)
		c.valueSame, c.valueRecent, c.valueWhole, c.valueNum = at(3*256), at(3*2*64), at(3), at(3*packNumV1)
		c.capped, c.capNum = at(2), at(packNumV1)
		c.deMatch, c.de, c.wipe = at(17*packNumV1), at(16*packNumV1), at(2*packNumV1)
		c.retract, c.retractNum = at(256*64), at(16*packNumV1)
		c.flow, c.flowSkew, c.flowKept, c.flowRecent = at(3), at(packNumV1), at(16), at(64)
		c.layerID, c.layerFirst, c.layerWhole, c.layerZ, c.meta = at(packNumV1), at(packNumV1), at(1), at(packNumV1), at(256)
	})
	m.past = make([]packPastV1, movePackHistory)
	m.sequences, m.corners = make([]int32, 1<<18), make([]int32, 1<<18)
	for i := range m.keyed {
		m.keyed[i] = make([]uint32, 1<<16)
	}
	return m
}

func newMoveTimerV1(mode int, defs [][8]uint32) *moveTimerV1 {
	m := &moveTimerV1{movePlanner: newMovePlanner(mode, defs), hv: make([]uint32, movePackHistory), clear: noClearance}
	m.eased = mode&planCorner != 0
	m.contexts(func(at func(size int) int) {
		c := &m.ctx
		c.speed, c.idle = at(2048*packNumV1), at(16*packNumV1)
		c.kind, c.cruise, c.placed, c.inner, c.place = at(16), at(packNumV1), at(1), at(packNumV1), at(packNumV1)
		c.time = at(16 * packNumV1)
		c.clearSame, c.clearNone, c.clearNum = at(64), at(1), at(2*packNumV1)
	})
	return m
}

func (m *moveCoderV1) bit(at, b int) {
	s := m.probs[at]
	p, n := s>>4, s&15
	q := p >> 4
	if q == 0 {
		q = 1
	}
	bound := (m.width >> 12) * q
	if n < 4 {
		n++
	}
	if b == 0 {
		m.width = bound
		p += (65535 - p) >> n
	} else {
		m.low += uint64(bound)
		m.width -= bound
		p -= p >> n
	}
	m.probs[at] = p<<4 | n
	if m.width < 1<<24 {
		m.renorm()
	}
}

func (m *moveCoderV1) flag(at int, b bool) bool {
	if b {
		m.bit(at, 1)
	} else {
		m.bit(at, 0)
	}
	return b
}

func (m *moveCoderV1) tree(at, n, v int) {
	node := 1
	for i := n - 1; i >= 0; i-- {
		b := v >> i & 1
		m.bit(at+node, b)
		node = node<<1 | b
	}
}

func (m *moveCoderV1) num(at, signed int) {
	v := uint32(signed)<<1 ^ uint32(int32(signed)>>31)
	if v == 0 {
		m.bit(at, 0)
		return
	}
	m.bit(at, 1)
	l := bits.Len32(v) - 1
	m.tree(at, 5, l)
	k := min(l, 2)
	m.tree(at+32+l*4, k, int(v>>(l-k))&(1<<k-1))
	m.raw(l-k, v&(1<<(l-k)-1))
}

func (m *movePackerV1) held(i int) int {
	if i > 0 && i < m.rows && i > m.rows-movePackHistory+2 {
		return i
	}
	return 0
}

func (m *movePackerV1) geometry(pr, r *moveRow) {
	c := &m.ctx
	const mask = movePackHistory - 1
	d := [3]int{r.x - pr.x, r.y - pr.y, r.z - pr.z}
	t, pt, bt := int(r.flags&15), int(pr.flags&15), int(m.before&15)
	same, q := 0, 0
	var from, twin *packPastV1
	m.near = [3]int{}
	if m.match >= 0 {
		q = m.match & mask
		twin, from = &m.past[q], &m.past[(m.match-1)&mask]
		m.near = [3]int{int(twin.x - from.x), int(twin.y - from.y), int(twin.z - from.z)}
		same = one(m.near == d && uint16(twin.flags) == uint16(r.flags))
		m.bit(c.match+m.trail*8+min(bits.Len(uint(m.matched)), 7), same)
		m.trail = (m.trail<<1 | same) & 7
		if same == 1 {
			m.matched++
		} else if m.matched = 0; m.trail == 0 {
			m.match = -1
		}
	}
	if same == 0 {
		k := m.flagsRecent.take(r.flags & 0xffff)
		m.tree(c.flags+(pt*16+bt)*64, 6, k)
		if k == 63 {
			m.raw(16, r.flags&0xffff)
		}
	}
	if m.flag(c.tool+t, r.flags>>16 != pr.flags>>16) {
		m.raw(16, r.flags>>16)
	}
	r.twin = -1
	if same == 0 {
		m.shape(pr, d, t)
	} else {
		r.twin = q
	}
	if d[2] != 0 {
		m.lastZ = d[2]
	}
	changed := one(r.flags != pr.flags)
	m.num(c.layer+changed*packNumV1, int(r.layer)-int(pr.layer))
	key := int(r.flags&15 | r.flags>>8&31<<4 | r.flags>>16&7<<9)
	m.state(pr, r, key, t, changed, same)
	var qv, ov [3]uint32
	if same == 1 {
		qv, ov = [3]uint32{twin.width, twin.height, twin.feed}, [3]uint32{from.width, from.height, from.feed}
	}
	bead := float64(float(r.height) * (float(r.width) - float64(float(r.height)*beadCorner)))
	now, was := [3]uint32{r.width, r.height, r.feed}, [3]uint32{pr.width, pr.height, pr.feed}
	for k := range now {
		m.value(k, now[k], was[k], qv[k], ov[k], key, (t*2+changed)*8, changed, same, t == 10 && bead > 0, bead)
	}
	diff := one(r.width != pr.width) | one(r.height != pr.height)<<1 | one(r.feed != pr.feed)<<2 | one(r.state != pr.state)<<3
	step := 1
	if same == 1 {
		step = int(twin.line) - int(from.line)
	}
	m.num(c.line+(t*64+diff*4+changed*2+same)*packNumV1, int(r.line)-int(pr.line)-step)
	l := length(float64(d[0]), float64(d[1]), float64(d[2])) / 1000
	role := int(r.flags >> 8 & 31)
	mm3, kept := float(r.mm3), float(pr.mm3)
	if t == 10 && l > 0 {
		if bead <= 0 {
			bead = 1
		}
		if same == 1 {
			m.num(c.deMatch+16*packNumV1, r.de-int(twin.de))
			kept = float(twin.mm3)
		} else {
			m.num(c.de+(changed*8+min(bits.Len32(uint32(round(l*1000)))/2, 7))*packNumV1, r.de-extrusion(m.flow[role]*bead*l/m.area*1e5))
		}
		by := float64(float32(m.area * float64(r.de) / 1e5 / l))
		off, stay := math.Abs(by-mm3), math.Abs(kept-mm3)
		use := 2
		if off <= 1e-4*mm3 {
			use = 0
		} else if stay <= 1e-4*mm3 {
			use = 1
		}
		if m.flag(c.flow, use != 0) && m.flag(c.flow+1, use != 1) {
			if skew := round((mm3/by - 1) * 10000); m.flag(c.flow+2, by > 0 && abs(skew) < 10000) {
				m.num(c.flowSkew, skew)
				mm3 = float64(float32(by * (1 + float64(skew)/10000)))
			} else {
				m.raw(32, r.mm3)
			}
			if r.de > 100000 || r.de > 2000 && math.Abs(by-mm3) > 0.1*mm3 {
				m.area = mm3 * l / (float64(r.de) / 1e5)
			}
		}
		if use == 0 {
			mm3 = by
		} else if use == 1 {
			mm3 = kept
		}
		m.flow[role] = mm3 / bead
	} else {
		if same == 1 {
			m.num(c.deMatch+t*packNumV1, r.de-int(twin.de))
		} else if t == 9 && l > 0 {
			guess := 0
			if p := length(float64(m.d[0][0]), float64(m.d[0][1]), 0); p > 0 && pt == 9 {
				guess = extrusion(float64(pr.de) * l * 1000 / p)
			}
			m.num(c.wipe+one(pt == 9)*packNumV1, r.de-guess)
		} else {
			k := m.retractRecent.take(uint32(int32(r.de)))
			m.tree(c.retract+(t*16+pt)*64, 6, k)
			if k == 63 {
				m.num(c.retractNum+t*packNumV1, r.de)
			}
		}
		if m.flag(c.flowKept+t, math.Abs(kept-mm3) > 1e-4*math.Abs(mm3)) {
			k := m.flowRecent.take(r.mm3)
			m.tree(c.flowRecent, 6, k)
			if k == 63 {
				m.raw(32, r.mm3)
			}
		} else {
			mm3 = kept
		}
	}
	r.mm3 = math.Float32bits(float32(mm3))
	m.remember(r, d)
	m.before = pr.flags
}

func (m *movePackerV1) shape(pr *moveRow, d [3]int, t int) {
	c := &m.ctx
	const mask = movePackHistory - 1
	cell := packHash(pr.x>>8, pr.y>>8)
	var guess [9][2]int
	var near [2]int
	d0, d1, d3 := &m.d[0], &m.d[1], &m.d[3]
	guess[1], guess[2], guess[3] = [2]int{d0[0], d0[1]}, [2]int{-d1[0], -d1[1]}, [2]int{d1[0], d1[1]}
	ax, ay, bx, by := float64(d0[0]), float64(d0[1]), float64(d1[0]), float64(d1[1])
	la, lb := length(ax, ay, 0), length(bx, by, 0)
	if la > 0 && lb > 0 {
		rx, ry := (float64(ax*bx)+float64(ay*by))/(la*lb), (float64(ay*bx)-float64(ax*by))/(la*lb)
		guess[4] = [2]int{round(float64(ax*rx) - float64(ay*ry)), round(float64(ax*ry) + float64(ay*rx))}
	}
	if j := m.held(int(m.corners[cell])); j > 0 {
		j, i := j&mask, (j-1)&mask
		at, was := &m.past[j], &m.past[i]
		guess[5] = [2]int{int(at.x) - pr.x, int(at.y) - pr.y}
		near = [2]int{int(at.x - was.x), int(at.y - was.y)}
	}
	guess[6], guess[7], guess[8] = [2]int{-d3[0], -d3[1]}, [2]int{d3[0], d3[1]}, [2]int{m.near[0], m.near[1]}
	pick := &m.xyPick[t]
	sel, level := pick.best(9)
	a, b := 0, 1
	if abs(d1[1]) > abs(d1[0]) {
		a, b = 1, 0
	}
	m.num(c.major+(sel*16+level)*packNumV1, d[a]-guess[sel][a])
	side := [5]int{guess[sel][b]}
	for k, w := range [4][2]int{{d0[a], d0[b]}, {d1[a], d1[b]}, {d3[a], d3[b]}, {near[a], near[b]}} {
		if w[0] != 0 {
			if v := round(float64(d[a]) * float64(w[1]) / float64(w[0])); abs(v) < 1<<21 {
				side[k+1] = v
			}
		}
	}
	minor := &m.minorPick[t]
	s, level := minor.best(5)
	m.num(c.minor+((s*16+level)*2+one(d[a] == guess[sel][a]))*packNumV1, d[b]-side[s])
	for k, v := range side {
		minor.learn(k, abs(d[b]-v))
	}
	for k, g := range guess {
		pick.learn(k, abs(d[0]-g[0])+abs(d[1]-g[1]))
	}
	still := one(d[0] == 0 && d[1] == 0)
	lift := [4]int{0, -m.lastZ, m.lastZ, 0}
	if la > 0 {
		if v := round(float64(d0[2]) * length(float64(d[0]), float64(d[1]), 0) / la); abs(v) < 1<<21 {
			lift[3] = v
		}
	}
	zs := &m.zPick[t*2+still]
	s, level = zs.best(4)
	m.num(c.z+(level*4+still*2+one(d0[2] != 0))*packNumV1, d[2]-lift[s])
	for k, v := range lift {
		zs.learn(k, abs(d[2]-v))
	}
	m.corners[cell] = int32(m.rows)
}

func (m *movePackerV1) state(pr, r *moveRow, key, t, changed, same int) {
	c := &m.ctx
	if m.stateIDs[r.state] < 0 {
		m.stateIDs[r.state] = int32(m.states)
	}
	id, was := uint32(m.stateIDs[r.state]), uint32(max(m.stateIDs[pr.state], 0))
	if m.rows == 0 {
		was = 0
	}
	def := m.defs[r.state]
	key = int(packHash(int(was), key) >> 2)
	fresh := int(id) == m.states
	if !m.flag(c.stateSame+(changed*2+same)*16+t, fresh || id != was) {
		m.keyed[3][key] = id + 1
		return
	}
	if k := m.keyed[3][key]; k > 0 && k-1 != was && !m.flag(c.stateKey+changed, k-1 != id) {
		m.keyed[3][key] = id + 1
		return
	}
	if m.flag(c.stateNew+changed, !fresh) {
		k := m.stateRecent.take(id)
		m.tree(c.stateRecent, 6, k)
		if k == 63 {
			m.raw(32, id)
		}
		m.keyed[3][key] = id + 1
		return
	}
	m.stateRecent.take(id)
	m.states++
	var old [8]uint32
	if id > 0 {
		old = m.defs[pr.state]
	}
	for k, v := range def {
		if !m.flag(c.defSame+k, v != old[k]) {
			continue
		}
		i := m.defRecent[k].take(v)
		m.tree(c.defRecent+k*64, 6, i)
		if i < 63 {
			continue
		}
		n, whole := packWhole(v, 1000, 1)
		if m.flag(c.defWhole+k, k < 6 && whole) {
			was, _ := packWhole(old[k], 1000, 1)
			m.num(c.defNum+k*packNumV1, n-was)
		} else {
			m.raw(32, v)
		}
	}
	m.keyed[3][key] = id + 1
}

func (m *movePackerV1) value(k int, v, was, qv, ov uint32, key, at, changed, same int, bounded bool, bead float64) {
	c := &m.ctx
	guess, how := was, 0
	if same == 1 && qv != ov {
		guess, how = qv, 1
	} else if g := m.keyed[k][key]; changed == 1 && g != 0 {
		guess, how = g, 2
	}
	m.keyed[k][key] = v
	if !m.flag(c.valueSame+k*256+at+how*2+same, v != guess) {
		return
	}
	i := m.valueRecent[k].take(v)
	m.tree(c.valueRecent+(k*2+changed)*64, 6, i)
	if i < 63 {
		return
	}
	scale, unit := 1e5, 1.0
	if k == 2 {
		scale, unit = 1000, feedUnit
	}
	n, whole := packWhole(v, scale, unit)
	if !m.flag(c.valueWhole+k, whole) {
		m.raw(32, v)
		return
	}
	if k == 2 && bounded {
		hit := 0
		for hit < 2 && !(math.Abs(float64(n)-m.caps[hit]/bead) < 200) {
			hit++
		}
		if !m.flag(c.capped, hit != 0) || !m.flag(c.capped+1, hit != 1) {
			m.num(c.capNum, n-round(m.caps[hit]/bead))
			if hit == 1 {
				m.caps[0], m.caps[1] = m.caps[1], m.caps[0]
			}
			return
		}
		m.caps[1] = float64(n) * bead
	}
	p, _ := packWhole(was, scale, unit)
	m.num(c.valueNum+k*packNumV1, n-p)
}

func (m *movePackerV1) remember(r *moveRow, d [3]int) {
	m.past[m.rows&(movePackHistory-1)] = packPastV1{x: int32(r.x), y: int32(r.y), z: int32(r.z), de: int32(r.de),
		flags: r.flags, feed: r.feed, width: r.width, height: r.height, line: r.line, mm3: r.mm3}
	m.d[3], m.d[2], m.d[1], m.d[0] = m.d[2], m.d[1], m.d[0], d
	m.rows++
	if m.match >= 0 {
		m.match++
	}
	if m.rows < 4 {
		return
	}
	h := uint32(0)
	for k := 2; k >= 0; k-- {
		h = (h ^ uint32(m.d[k][0])) * 0x9e3779b1
		h = (h>>15 ^ h ^ uint32(m.d[k][1])) * 0x85ebca77
	}
	h >>= 14
	if m.match < 0 || m.matched == 0 {
		if j := m.held(int(m.sequences[h])); j > 0 && j != m.match {
			m.match, m.matched, m.trail = j, 0, 7
		}
	}
	m.sequences[h] = int32(m.rows)
}

func (m *moveTimerV1) motion(rows []moveRow) {
	c, base := &m.ctx, m.rows
	m.rows += len(rows)
	missed := 0
	for i := range rows {
		r, p := &rows[i], &m.plans[i]
		t := int(r.flags & 15)
		took := 0.0
		if p.length > 0 {
			v0 := float64(m.v) / 100
			reach := float64(2 * p.accel * p.length)
			low, high := math.Sqrt(max(0, float64(v0*v0)-reach)), math.Sqrt(float64(v0*v0)+reach)
			guess := round(max(low, min(high, m.limits[i], p.speed)) * 100)
			plan, told, how := guess, 0, 0
			if r.twin >= 0 {
				told, how = int(m.hv[r.twin]), 1
				if abs(told-plan) > 1+plan/2000 {
					how = 2
					if m.twinPick.cost[1] < m.twinPick.cost[0] {
						guess, how = told, 3
					}
				}
			}
			off := r.v - guess
			if abs(off) <= 1+r.v/2000 {
				off = 0
			}
			nt := 0
			if i+1 < len(rows) {
				nt = int(rows[i+1].flags & 15)
			}
			m.num(c.speed+(((t*16+nt)*2+missed)*4+how)*packNumV1, off)
			missed = one(off != 0)
			m.missed += bits.Len32(uint32(abs(off)))
			r.v = guess + off
			if how > 1 {
				m.twinPick.learn(0, abs(r.v-plan))
				m.twinPick.learn(1, abs(r.v-told))
			}
			v1 := float64(r.v) / 100
			top := p.top(v0, v1)
			at, n, time := packMotion(p, v0, v1, top, t >= 8)
			ok := r.fits(p, at, n) && (n == 0 || math.Abs(r.cruise-top) < 0.02+top*1e-3)
			if m.flag(c.kind+t, !ok) {
				m.missed += 8
				model := round(top * 100)
				if r.inner > 0 {
					top = r.cruise
				}
				top = float64(max(round(top*100), 1)) / 100
				m.num(c.cruise, round(top*100)-model)
				at, n, time = packMotion(p, v0, v1, top, t >= 8)
				if r.inner > 0 {
					m.lift(p, v0, v1, top)
				}
				if m.flag(c.placed, !r.fits(p, at, n)) {
					m.num(c.inner, r.inner)
					for j := 0; j < r.inner; j++ {
						m.num(c.place, round(r.along(p, j)*250))
					}
				}
			}
			took = time
		} else {
			m.num(c.idle+t*packNumV1, r.v-m.v)
		}
		late := m.late + r.time - took
		ticks := round(late * 1e4)
		if math.Abs(late) < 5e-4 && math.Abs(r.time-took) < 1.5e-4 {
			ticks = 0
		}
		m.late = late - float64(ticks)/1e4
		m.num(c.time+t*packNumV1, ticks)
		m.v = r.v
		m.hv[(base+i)&(movePackHistory-1)] = uint32(max(r.v, 0))
		for j := 0; j <= r.inner; j++ {
			v := r.clear[j]
			if m.flag(c.clearSame+(one(m.clear == noClearance)*2+one(j < r.inner))*16+t, v != m.clear) {
				if m.clear == noClearance || !m.flag(c.clearNone, v == noClearance) {
					m.num(c.clearNum+one(m.clear == noClearance)*packNumV1, v-m.lastClear)
					m.lastClear = v
				}
			}
			m.clear = v
		}
	}
}

func packModeV1(f io.ReadSeeker) (int, error) {
	if _, err := f.Seek(0, io.SeekStart); err != nil {
		return 0, err
	}
	s, err := openMoveSource(f, packGridV1)
	if err != nil {
		return 0, err
	}
	skip := int64(max(0, s.moves/2-movePackBlock/2))
	at := int64(movesHeaderMin) + int64(len(s.stateIDs))*32 + skip*extMoveStride
	if _, err := f.Seek(at, io.SeekStart); err != nil {
		return 0, err
	}
	s.r.Reset(f)
	s.left -= int(skip)
	rows, _, err := s.block(nil, movePackBlock)
	if err != nil || len(rows) == 0 {
		return 0, err
	}
	best, fewest := 0, math.MaxInt
	tried := make([]moveRow, len(rows))
	m := newMoveTimerV1(0, s.defs)
	for _, mode := range planModesV1 {
		copy(tried, rows)
		for i := range tried {
			tried[i].twin = -1
		}
		m.mode, m.eased, m.v, m.rows, m.missed, m.lastX, m.lastY = mode, mode&planCorner != 0, tried[0].v, 0, 0, 0, 0
		m.start()
		m.plan(tried, tried[0].x, tried[0].y, tried[0].z)
		m.motion(tried)
		if m.missed < fewest {
			best, fewest = mode, m.missed
		}
	}
	return best, nil
}

type packJob struct {
	rows  []moveRow
	moves int
	from  moveRow
	coder rangeCoder
}

func (s *moveSource) encode(m *movePackerV1, t *moveTimerV1, frame func(coder *rangeCoder, a, b int) error) error {
	free, parsed, shaped := make(chan *packJob, 3), make(chan *packJob, 1), make(chan *packJob, 1)
	for range cap(free) {
		free <- &packJob{}
	}
	stop := make(chan struct{})
	var work sync.WaitGroup
	defer work.Wait()
	defer close(stop)
	work.Add(2)
	send := func(to chan *packJob, job *packJob) bool {
		select {
		case to <- job:
			return true
		case <-stop:
			return false
		}
	}
	var parseErr, shapeErr error
	go func() {
		defer work.Done()
		defer close(parsed)
		defer packRecover(&parseErr)
		for k, done := 0, 0; done < s.moves; k++ {
			var job *packJob
			select {
			case job = <-free:
			case <-stop:
				return
			}
			if job.rows, job.moves, parseErr = s.block(job.rows, int(transferBlockSize(k))); parseErr != nil {
				return
			}
			done += job.moves
			if !send(parsed, job) {
				return
			}
		}
	}()
	go func() {
		defer work.Done()
		defer close(shaped)
		defer packRecover(&shapeErr)
		for job := range parsed {
			m.restart(job.coder.out)
			job.from = m.prev
			from := &job.from
			for i := range job.rows {
				m.geometry(from, &job.rows[i])
				from = &job.rows[i]
			}
			m.prev = *from
			job.coder = m.rangeCoder
			if !send(shaped, job) {
				return
			}
		}
	}()
	for job := range shaped {
		t.rangeCoder = job.coder
		t.plan(job.rows, job.from.x, job.from.y, job.from.z)
		t.motion(job.rows)
		if err := frame(&t.rangeCoder, job.moves, len(job.rows)); err != nil {
			return err
		}
		job.coder.out = t.out
		free <- job
	}
	return errors.Join(parseErr, shapeErr)
}

func encodeMovePackV1(src io.Reader, dst io.Writer, flush func() error) error {
	f, ok := src.(io.ReadSeeker)
	if !ok {
		return errUnpackable
	}
	mode, err := packModeV1(f)
	if err != nil {
		return err
	}
	if _, err := f.Seek(0, io.SeekStart); err != nil {
		return err
	}
	s, err := openMoveSource(f, packGridV1)
	if err != nil {
		return err
	}
	le := binary.LittleEndian
	copy(s.head, movePackV1Magic)
	le.PutUint32(s.head[40:], uint32(len(s.defs)))
	le.PutUint32(s.head[56:], movePackBlock)
	le.PutUint32(s.head[60:], uint32(mode))
	if err := writeAll(dst, s.head); err != nil {
		return err
	}
	frame := func(coder *rangeCoder, a, b int) error {
		if err := writeAll(dst, coder.frame(a, b)); err != nil {
			return err
		}
		return flush()
	}
	m := newMovePackerV1(s.defs)
	if err := s.encode(m, newMoveTimerV1(mode, s.defs), frame); err != nil {
		return err
	}
	m.start()
	return m.tail(s, frame)
}

func (m *movePackerV1) tail(s *moveSource, frame func(coder *rangeCoder, a, b int) error) error {
	c, le := &m.ctx, binary.LittleEndian
	table := make([]byte, s.layers*16+s.meta)
	if _, err := io.ReadFull(s.r, table); err != nil {
		return fmt.Errorf("move stream layers: %w", err)
	}
	id, first, z := 0, 0, 0
	for i := 0; i < s.layers; i++ {
		l := table[i*16:]
		nid, nfirst := int(le.Uint32(l)), int(le.Uint64(l[4:]))
		m.num(c.layerID, nid-id)
		m.num(c.layerFirst, nfirst-first)
		v := le.Uint32(l[12:])
		n, whole := packWhole(v, 1e6, 1)
		if m.flag(c.layerWhole, whole) {
			m.num(c.layerZ, n-z)
			z = n
		} else {
			m.raw(32, v)
		}
		id, first = nid, nfirst
	}
	for _, b := range table[s.layers*16:] {
		m.tree(c.meta, 8, int(b))
	}
	return frame(&m.rangeCoder, s.layers, s.meta)
}
