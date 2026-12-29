package main

import (
	"bufio"
	"encoding/binary"
	"fmt"
	"io"
	"math"
	"math/bits"
	"runtime"
	"slices"
	"sync"
	"sync/atomic"
)

const (
	movePackMagic   = "ORCAMP02"
	movePackForm    = "mp2"
	movePackSuffix  = ".mp2"
	movePackLead    = 1 << 16
	movePackPiece   = 1 << 17
	movePackSegment = 1 << 20
	movePackReaders = 6
	movePackWorkers = 8
	packNum         = 88
	packSeed        = 56
)

var movePackStart = [...]int{1 << 10, movePackBlock, movePackLead}

var packGridV2 = packGrid{scale: [3]float64{100, 1000, 2000}, unit: [3]float64{1, 1, 1}, clear: 100}

var planModes = []int{
	planCurve | planScaled,
	planCurve,
	planScaled | planReverse,
	planCorner,
	planCorner | planCurve,
	planCorner | planSmooth,
	planCorner | planSmooth | planCurve,
}

type packCoder struct {
	rangeCoder
	probs []uint16
}

type packPast struct {
	x, y, z, de      int32
	flags, feed      uint32
	width, height    uint32
	line, mm3, state uint32
	flow             float32
}

type packTimed struct {
	v                   uint32
	clear, time, cruise int32
}

type packShapes struct {
	xyPick, minorPick         [16]packPick
	zPick                     [32]packPick
	valPick                   [2]packPick
	dePick                    [32]packPick
	last, prior               [2]int
	flagsRecent               packRecent
	valueRecent               [3]packRecent
	retractRecent, flowRecent packRecent
	caps                      [4]float64
	roleCap, flow             [32]float64
	area                      [16]float64
}

type movePacker struct {
	packCoder
	packShapes
	ctx struct {
		match, flags, tool, major, minor, z, layer, line        int
		stateSame, stateTwin, stateKey, stateNew, stateRecent   int
		stateFar                                                int
		valueSame, valueNear, valueOld, valueRecent, valueWhole int
		valueNum, capped, capNum                                int
		deMatch, de, wipe, retract, retractNum                  int
		flow, flowSkew, flowKept, flowRecent                    int
	}

	rows                                      int
	past                                      []packPast
	sequences, corners, cornersRole, seqFuzzy []int32
	twinState                                 []uint32
	keyed                                     [4][]uint32
	states                                    uint32
	stateRecent                               packRecent
	match, matched, trail                     int
	shadow, shadowMiss, shadowRow             int
	near                                      [3]int
	prev                                      moveRow
	before                                    uint32
	bead                                      float64
	beadWidth, beadHeight                     uint32
	d                                         [4][3]int
	lastZ                                     int
	slopeX, slopeY                            float64
}

type packTimes struct {
	twinPick, clearPick packPick
	lastTime            [16]int
}

type moveTimer struct {
	packCoder
	packTimes
	movePlanner
	ctx struct {
		speed, idle, kind, cruise, placed, inner, place, time int
		clearInSame, clearInNone, clearInNum                  int
		clearEndSame, clearEndNone, clearEndTwin, clearEndNum int
	}

	rows                                  int
	past                                  []packTimed
	late                                  float64
	clearIn, lastClearIn                  int
	clearEnd, lastClearEnd, priorClearEnd int
}

type packLearned struct {
	packShapes
	packTimes
	planReach
	pack, timer []uint16
}

func (m *packCoder) contexts(lay func(at func(size int) int)) {
	n := 0
	lay(func(size int) int {
		n += size
		return n - size
	})
	m.probs = make([]uint16, n)
	for i := range m.probs {
		m.probs[i] = 4096 << 3
	}
	m.start()
}

func (m *packCoder) bit(at, b int) {
	s := &m.probs[at]
	p, n := uint32(*s)>>3, uint32(*s)&7
	if n < 4 {
		n++
	}
	bound := (m.width >> 12) * (p >> 1)
	if b == 0 {
		m.width = bound
		p += (8191 - p) >> n
	} else {
		m.low += uint64(bound)
		m.width -= bound
		p -= p >> n
	}
	*s = uint16(p<<3 | n)
	if m.width < 1<<24 {
		m.renorm()
	}
}

func (m *packCoder) flag(at int, b bool) bool {
	if b {
		m.bit(at, 1)
	} else {
		m.bit(at, 0)
	}
	return b
}

func (m *packCoder) tree(at, n, v int) {
	node := 1
	for i := n - 1; i >= 0; i-- {
		b := v >> i & 1
		m.bit(at+node, b)
		node = node<<1 | b
	}
}

func (m *packCoder) num(at, signed int) {
	if signed == 0 {
		m.bit(at, 0)
		return
	}
	m.bit(at, 1)
	mag := uint32(abs(signed))
	l := bits.Len32(mag) - 1
	if l < 4 {
		m.bit(at+1, 0)
		m.tree(at+2, 2, l)
	} else {
		m.bit(at+1, 1)
		m.tree(at+6, 4, min(l-4, 15))
		if l >= 19 {
			m.raw(4, uint32(l-19))
		}
	}
	if l == 0 {
		m.flag(at+22, signed < 0)
		return
	}
	m.flag(at+23, signed < 0)
	if l > 20 {
		m.raw(l, mag&(1<<l-1))
		return
	}
	k := min(l, 2)
	m.tree(at+24+(l-1)*3, k, int(mag>>(l-k))&(1<<k-1))
	m.raw(l-k, mag&(1<<(l-k)-1))
}

func newMovePacker() *movePacker {
	m := &movePacker{past: make([]packPast, movePackHistory)}
	m.contexts(func(at func(size int) int) {
		c := &m.ctx
		c.match = at(64)
		c.flags, c.tool = at(256*64+256), at(16)
		c.major = at(13 * 16 * packNum)
		c.minor = at(7 * 16 * 4 * packNum)
		c.z = at(7 * 16 * 2 * packNum)
		c.layer = at(2 * packNum)
		c.line = at(4 * 64 * packNum)
		c.stateSame, c.stateTwin, c.stateKey, c.stateNew = at(128), at(6), at(2), at(2)
		c.stateRecent, c.stateFar = at(64), at(packNum)
		c.valueSame, c.valueNear, c.valueOld, c.valueRecent = at(3*256), at(6), at(6), at(3*2*64)
		c.valueWhole, c.valueNum = at(3), at(3*packNum)
		c.capped, c.capNum = at(5), at(packNum)
		c.deMatch, c.de, c.wipe = at(17*packNum), at(16*packNum), at(2*packNum)
		c.retract, c.retractNum = at(256*64), at(16*packNum)
		c.flow, c.flowSkew, c.flowKept, c.flowRecent = at(32), at(packNum), at(16), at(64)
	})
	m.sequences, m.corners = make([]int32, 1<<18), make([]int32, 1<<17)
	m.cornersRole, m.seqFuzzy = make([]int32, 1<<17), make([]int32, 1<<17)
	m.twinState = make([]uint32, 1<<16)
	for i := range m.keyed {
		m.keyed[i] = make([]uint32, 1<<16)
	}
	for i := range m.area {
		m.area[i] = startArea
	}
	m.begin(&moveRow{}, 0)
	return m
}

func newMoveTimer(mode int, defs [][8]uint32) *moveTimer {
	m := &moveTimer{movePlanner: newMovePlanner(mode, defs), past: make([]packTimed, movePackHistory)}
	m.shape(mode)
	m.contexts(func(at func(size int) int) {
		c := &m.ctx
		c.speed, c.idle = at(128*packNum), at(16*packNum)
		c.kind, c.cruise, c.placed, c.inner, c.place = at(48), at(2*packNum), at(2), at(packNum), at(2*packNum)
		c.time = at(16 * packNum)
		c.clearInSame, c.clearInNone, c.clearInNum = at(32), at(1), at(2*packNum)
		c.clearEndSame, c.clearEndNone, c.clearEndTwin, c.clearEndNum = at(32), at(1), at(2), at(8*packNum)
	})
	m.begin(0, noClearance)
	return m
}

func (m *movePlanner) shape(mode int) {
	m.mode, m.eased = mode, mode&planSmooth != 0
	if m.smooth = float64(mode>>8) / 10000; m.smooth <= 0 {
		m.smooth = 0.5
	}
}

func (m *movePacker) begin(from *moveRow, states uint32) {
	for _, t := range [][]int32{m.sequences, m.corners, m.cornersRole, m.seqFuzzy} {
		clear(t)
	}
	clear(m.twinState)
	for _, t := range m.keyed {
		clear(t)
	}
	m.prev, m.before, m.states, m.stateRecent = *from, from.flags, states, packRecent{}
	m.rows, m.match, m.matched, m.trail, m.shadow, m.shadowMiss = 0, -1, 0, 0, -1, 0
	m.d, m.lastZ, m.slopeX, m.slopeY = [4][3]int{}, 0, 0, 0
	m.bead, m.beadWidth, m.beadHeight = 0, 0, 0
	m.start()
}

func (m *moveTimer) begin(v, clear int) {
	m.rows, m.v, m.late, m.lastX, m.lastY = 0, v, 0, 0, 0
	m.clearIn, m.clearEnd = clear, clear
	if clear == noClearance {
		clear = 0
	}
	m.lastClearIn, m.lastClearEnd, m.priorClearEnd = clear, clear, clear
}

func (m *movePacker) teach(t *moveTimer) *packLearned {
	return &packLearned{m.packShapes, t.packTimes, t.planReach, slices.Clone(m.probs), slices.Clone(t.probs)}
}

func (m *movePacker) learn(t *moveTimer, from *packLearned) {
	m.packShapes, t.packTimes, t.planReach = from.packShapes, from.packTimes, from.planReach
	copy(m.probs, from.pack)
	copy(t.probs, from.timer)
}

func (m *movePacker) held(i int) int {
	if i > 0 && i < m.rows && i > m.rows-movePackHistory+2 {
		return i
	}
	return 0
}

func (m *movePacker) step(j int) (at, by *packPast, d [3]int) {
	at, by = &m.past[j&(movePackHistory-1)], &m.past[(j-1)&(movePackHistory-1)]
	return at, by, [3]int{int(at.x - by.x), int(at.y - by.y), int(at.z - by.z)}
}

func speedBucket(t int) int { return max(t-7, 0) }

func (m *movePacker) geometry(r *moveRow) {
	c, pr := &m.ctx, &m.prev
	d := [3]int{r.x - pr.x, r.y - pr.y, r.z - pr.z}
	t, pt, bt := int(r.flags&15), int(pr.flags&15), int(m.before&15)
	same := 0
	var twin, from *packPast
	m.near = [3]int{}
	r.twin, r.near = -1, -1
	if m.match >= 0 {
		twin, from, m.near = m.step(m.match)
		same = one(m.near == d && uint16(twin.flags) == uint16(r.flags))
		m.bit(c.match+m.trail*8+min(bits.Len(uint(m.matched)), 7), same)
		m.trail = (m.trail<<1 | same) & 7
		if same == 1 {
			r.twin = m.match & (movePackHistory - 1)
			m.matched++
			m.shadow, m.shadowMiss = m.match, 0
		} else if m.matched = 0; m.trail == 0 {
			m.match = -1
		}
	}
	if same == 0 {
		if kind := r.flags & 0xffff; m.flag(c.flags+256*64+pt*16+bt, kind != pr.flags&0xffff) {
			k := m.flagsRecent.take(kind)
			m.tree(c.flags+(pt*16+bt)*64, 6, k)
			if k == 63 {
				m.raw(16, kind)
			}
		}
	}
	if m.flag(c.tool+t, r.flags>>16 != pr.flags>>16) {
		m.raw(16, r.flags>>16)
	}
	if same == 0 {
		r.near = m.shape(d, t, r.flags)
	}
	if d[2] != 0 {
		m.lastZ = d[2]
	}
	changed := one(r.flags != pr.flags)
	m.num(c.layer+changed*packNum, int(r.layer)-int(pr.layer))
	key := int(r.flags&15 | r.flags>>8&31<<4 | r.flags>>16&7<<9)
	var qv, ov, nv, nov [3]uint32
	var qs, qo uint32
	if same == 1 {
		qs, qo = twin.state, from.state
		qv, ov = [3]uint32{twin.width, twin.height, twin.feed}, [3]uint32{from.width, from.height, from.feed}
	}
	m.state(r.state, key, t, changed, same, qs, qo)
	var beside *packPast
	if r.near >= 0 {
		beside = &m.past[r.near]
		was := &m.past[(r.near-1)&(movePackHistory-1)]
		nv, nov = [3]uint32{beside.width, beside.height, beside.feed}, [3]uint32{was.width, was.height, was.feed}
	}
	if r.width != m.beadWidth || r.height != m.beadHeight {
		h := float(r.height)
		m.bead, m.beadWidth, m.beadHeight = float64(h*(float(r.width)-float64(h*beadCorner))), r.width, r.height
	}
	bead := m.bead
	now, was := [3]uint32{r.width, r.height, r.feed}, [3]uint32{pr.width, pr.height, pr.feed}
	role := int(r.flags >> 8 & 31)
	for k := range now {
		m.value(k, now[k], was[k], qv[k], ov[k], nv[k], nov[k], key, (t*2+changed)*8, changed, same, t == 10 && bead > 0, bead, role)
	}
	diff := one(r.width != pr.width) | one(r.height != pr.height)<<1 | one(r.feed != pr.feed)<<2 | one(r.state != pr.state)<<3
	step := 1
	if same == 1 {
		step = int(twin.line) - int(from.line)
	}
	m.num(c.line+(speedBucket(t)*64+diff*4+changed*2+same)*packNum, int(r.line)-int(pr.line)-step)
	l := 0.0
	if t == 10 || t == 9 {
		l = length(float64(d[0]), float64(d[1]), float64(d[2])) / 1000
	}
	mm3, kept, flow := float(r.mm3), float(pr.mm3), 0.0
	if same == 1 && t == 10 && l > 0 {
		kept = float(twin.mm3)
	}
	if t == 10 && l > 0 {
		area := &m.area[r.flags>>16&15]
		if bead <= 0 {
			bead = 1
		}
		moved := 0
		if same == 1 {
			moved = one(r.de != int(twin.de))
			m.num(c.deMatch+16*packNum, r.de-int(twin.de))
		} else {
			a := extrusion(m.flow[role] * bead * l / *area * 1e5)
			b := a
			if beside != nil && beside.flow > 0 {
				b = extrusion(float64(beside.flow) * bead * l / *area * 1e5)
			}
			pick, guess := &m.dePick[role], a
			if pick.cost[1] < pick.cost[0] {
				guess = b
			}
			m.num(c.de+(changed*8+min(bits.Len32(uint32(round(l*1000)))/2, 7))*packNum, r.de-guess)
			pick.learn(0, abs(r.de-a))
			pick.learn(1, abs(r.de-b))
		}
		by := float64(float32(*area * float64(r.de) / 1e5 / l))
		agree := math.Abs(by-kept) <= 2e-4*max(by, kept)
		at := c.flow + (one(r.de < 500)*2+one(agree))*4
		first, second := by, kept
		if same == 1 {
			at = c.flow + (4+moved*2+one(agree))*4
			first, second = kept, by
		}
		near := func(v float64) bool { return math.Abs(v-mm3) <= 1e-4*mm3 }
		if !m.flag(at, !near(first)) {
			mm3 = first
		} else if !agree && !m.flag(at+1, !near(second)) {
			mm3 = second
		} else {
			if skew := round((mm3/by - 1) * 10000); m.flag(at+2, by > 0 && abs(skew) < 10000) {
				m.num(c.flowSkew, skew)
				mm3 = float64(float32(by * (1 + float64(skew)/10000)))
			} else {
				m.raw(32, r.mm3)
			}
			if r.de > 100000 || r.de > 2000 && math.Abs(by-mm3) > 0.1*mm3 {
				*area = mm3 * l / (float64(r.de) / 1e5)
			}
		}
		flow = mm3 / bead
		m.flow[role] = flow
	} else {
		if same == 1 {
			m.num(c.deMatch+t*packNum, r.de-int(twin.de))
		} else if t == 9 && l > 0 {
			guess := 0
			if p := length(float64(m.d[0][0]), float64(m.d[0][1]), 0); p > 0 && pt == 9 {
				guess = extrusion(float64(pr.de) * l * 1000 / p)
			}
			m.num(c.wipe+one(pt == 9)*packNum, r.de-guess)
		} else {
			k := m.retractRecent.take(uint32(int32(r.de)))
			m.tree(c.retract+(t*16+pt)*64, 6, k)
			if k == 63 {
				m.num(c.retractNum+t*packNum, r.de)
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
	m.remember(r, d, float32(flow))
	m.before = pr.flags
	pr.line, pr.flags, pr.layer, pr.state = r.line, r.flags, r.layer, r.state
	pr.feed, pr.width, pr.height, pr.mm3 = r.feed, r.width, r.height, r.mm3
	pr.x, pr.y, pr.z, pr.de = r.x, r.y, r.z, r.de
}

func extrusion(v float64) int {
	if !(math.Abs(v) < 1<<29) {
		return 0
	}
	return round(v)
}

func miss(d [3]int, x, y int) int { return abs(d[0]-x) + abs(d[1]-y) }

func (m *movePacker) shape(d [3]int, t int, flags uint32) int {
	c, pr := &m.ctx, &m.prev
	const mask = movePackHistory - 1
	cell := packHash(pr.x>>8, pr.y>>8) >> 1
	roleCell := (cell ^ (flags&0x1f0f)*2654435761>>15) & (1<<17 - 1)
	corner, cornerRole := m.held(int(m.corners[cell])), m.held(int(m.cornersRole[roleCell]))
	var guess [13][2]int
	var near, role, shadow [3]int
	side, shadowRow := 0, -1
	d0, d1, d3 := &m.d[0], &m.d[1], &m.d[3]
	guess[1], guess[2], guess[3] = [2]int{d0[0], d0[1]}, [2]int{-d1[0], -d1[1]}, [2]int{d1[0], d1[1]}
	ax, ay, bx, by := float64(d0[0]), float64(d0[1]), float64(d1[0]), float64(d1[1])
	la := 0.0
	if d0[0] != 0 || d0[1] != 0 {
		la = length(ax, ay, 0)
		if d1[0] != 0 || d1[1] != 0 {
			inv := 1 / (la * length(bx, by, 0))
			rx, ry := (float64(ax*bx)+float64(ay*by))*inv, (float64(ay*bx)-float64(ax*by))*inv
			guess[4] = [2]int{round(float64(ax*rx) - float64(ay*ry)), round(float64(ax*ry) + float64(ay*rx))}
		}
	}
	if corner > 0 {
		var at *packPast
		at, _, near = m.step(corner)
		side = corner
		guess[5], guess[9] = [2]int{int(at.x) - pr.x, int(at.y) - pr.y}, [2]int{near[0], near[1]}
	}
	guess[6], guess[7] = [2]int{d3[0], d3[1]}, [2]int{m.near[0], m.near[1]}
	if cornerRole > 0 {
		var at *packPast
		at, _, role = m.step(cornerRole)
		guess[8], guess[10] = [2]int{int(at.x) - pr.x, int(at.y) - pr.y}, [2]int{role[0], role[1]}
		if side == 0 {
			side = cornerRole
		}
	}
	if j := m.held(m.shadow); j > 0 {
		var at *packPast
		at, _, shadow = m.step(j)
		shadowRow = j
		guess[11], guess[12] = [2]int{shadow[0], shadow[1]}, [2]int{int(at.x) - pr.x, int(at.y) - pr.y}
	}
	pick := &m.xyPick[t]
	sel, level := pick.best(13)
	gx, gy := guess[sel][0], guess[sel][1]
	if gx == 0 && gy == 0 {
		gx, gy = d0[0], d0[1]
	}
	a := one(abs(gy) > abs(gx))
	b := 1 - a
	off := d[a] - guess[sel][a]
	m.num(c.major+(sel*16+level)*packNum, off)
	along := [7]int{guess[sel][b]}
	if d[a] != 0 {
		for k, w := range [6][2]int{{d0[a], d0[b]}, {d1[a], d1[b]}, {d3[a], d3[b]}, {near[a], near[b]}, {guess[4][a], guess[4][b]}, {shadow[a], shadow[b]}} {
			if w[0] != 0 && w[1] != 0 {
				if v := round(float64(d[a]) * float64(w[1]) / float64(w[0])); abs(v) < 1<<21 {
					along[k+1] = v
				}
			}
		}
	}
	minor := &m.minorPick[t]
	s, level := minor.best(7)
	m.num(c.minor+((s*16+level)*4+min(bits.Len32(uint32(abs(off)))>>1, 3))*packNum, d[b]-along[s])
	for k, v := range along {
		minor.learn(k, abs(d[b]-v))
	}
	for k := range guess {
		pick.learn(k, miss(d, guess[k][0], guess[k][1]))
	}
	if m.shadow >= 0 {
		m.shadowMiss++
		if best := miss(d, shadow[0], shadow[1]); best <= 200 {
			m.shadowMiss = 0
		} else {
			by := 0
			for _, k := range [4]int{1, -1, 2, -2} {
				if j := m.held(m.shadow + k); j > 0 {
					if _, _, v := m.step(j); miss(d, v[0], v[1]) < best {
						best, by = miss(d, v[0], v[1]), k
					}
				}
			}
			if by != 0 && best <= 150 {
				m.shadow += by
				m.shadowMiss, shadowRow = 0, m.shadow
			} else if m.shadowMiss >= 3 {
				m.shadow = -1
			}
		}
	}
	if m.shadow < 0 {
		j, v := corner, near
		if cornerRole > 0 {
			j, v = cornerRole, role
		}
		if j > 0 && miss(d, v[0], v[1]) <= 200 {
			m.shadow, m.shadowMiss, shadowRow = j, 0, j
		}
	}
	still := one(d[0] == 0 && d[1] == 0)
	lift := [7]int{0, -m.lastZ, m.lastZ, 0, 0, 0, shadow[2]}
	if d0[2] != 0 && la > 0 {
		if v := round(float64(d0[2]) * length(float64(d[0]), float64(d[1]), 0) / la); abs(v) < 1<<21 {
			lift[3] = v
		}
	}
	if side > 0 {
		if _, _, v := m.step(side); abs(v[2]) < 1<<21 {
			lift[4] = v[2]
		}
	}
	if m.slopeX != 0 || m.slopeY != 0 {
		if v := round(float64(m.slopeX*float64(d[0])) + float64(m.slopeY*float64(d[1]))); abs(v) < 1<<21 {
			lift[5] = v
		}
	}
	zs := &m.zPick[t*2+still]
	s, level = zs.best(7)
	m.num(c.z+((s*16+level)*2+still)*packNum, d[2]-lift[s])
	for k, v := range lift {
		zs.learn(k, abs(d[2]-v))
	}
	if (d[2] != 0 || d0[2] != 0) && still == 0 {
		if det := float64(d[0]*d0[1] - d[1]*d0[0]); math.Abs(det) > 1e4 {
			gx, gy := float64(d[2]*d0[1]-d0[2]*d[1])/det, float64(d[0]*d0[2]-d0[0]*d[2])/det
			if math.Abs(gx) < 10 && math.Abs(gy) < 10 {
				m.slopeX, m.slopeY = float64(m.slopeX*0.5)+float64(gx*0.5), float64(m.slopeY*0.5)+float64(gy*0.5)
			}
		}
	}
	m.corners[cell], m.cornersRole[roleCell] = int32(m.rows), int32(m.rows)
	if shadowRow >= 0 {
		return shadowRow & mask
	}
	if side > 0 {
		return side & mask
	}
	return -1
}

func (m *movePacker) state(id uint32, key, t, changed, same int, qs, qo uint32) {
	c, was := &m.ctx, m.prev.state
	key = int(packHash(int(was), key) >> 2)
	fresh, moved := id == m.states, one(qs != qo)
	keyed, twin := &m.keyed[3][key], &m.twinState[qs&0xffff]
	guess, twinned := *keyed, *twin
	*keyed = id + 1
	if same == 1 {
		*twin = id + 1
	}
	if !m.flag(c.stateSame+((changed*2+same)*2+moved)*16+t, fresh || id != was) {
		return
	}
	if moved == 1 {
		tried := was
		if twinned > 0 && twinned-1 != was {
			tried = twinned - 1
			if !m.flag(c.stateTwin+changed, tried != id) {
				return
			}
		}
		if next := was + qs - qo; next < m.states && next != was && next != tried {
			tried = next
			if !m.flag(c.stateTwin+2+changed, tried != id) {
				return
			}
		}
		if qs != was && qs != tried && !m.flag(c.stateTwin+4+changed, qs != id) {
			return
		}
	}
	if guess > 0 && guess-1 != was && !m.flag(c.stateKey+changed, guess-1 != id) {
		return
	}
	k := m.stateRecent.take(id)
	if !m.flag(c.stateNew+changed, !fresh) {
		m.states++
		return
	}
	m.tree(c.stateRecent, 6, k)
	if k == 63 {
		m.num(c.stateFar, int(id)-int(m.states))
		m.states = max(m.states, id+1)
	}
}

func (m *movePacker) value(k int, v, was, qv, ov, nv, nov uint32, key, at, changed, same int, bounded bool, bead float64, role int) {
	c := &m.ctx
	guess, how := was, 0
	if same == 1 && qv != ov {
		guess, how = qv, 1
	} else if same == 0 && k < 2 && nv != 0 && nv != nov && nv != was {
		guess, how = nv, 3
	} else if g := m.keyed[k][key]; changed == 1 && g != 0 {
		guess, how = g, 2
	}
	m.keyed[k][key] = v
	if !m.flag(c.valueSame+k*256+at+how*2+same, v != guess) {
		return
	}
	if same == 0 && nv != 0 && nv != guess && !m.flag(c.valueNear+k*2+changed, v != nv) {
		return
	}
	i := m.valueRecent[k].take(v)
	if m.flag(c.valueOld+k*2+changed, i < 63) {
		m.tree(c.valueRecent+(k*2+changed)*64, 6, i)
		return
	}
	scale := packGridV2.scale[(k+1)%3]
	n, whole := packWhole(v, scale, 1)
	if !m.flag(c.valueWhole+k, whole) {
		m.raw(32, v)
		return
	}
	p, _ := packWhole(was, scale, 1)
	if k < 2 {
		guess := [3]int{p, 2*m.last[k] - m.prior[k], p}
		if nv != 0 {
			guess[2], _ = packWhole(nv, scale, 1)
		}
		sel, _ := m.valPick[k].best(3)
		m.num(c.valueNum+k*packNum, n-guess[sel])
		for j, g := range guess {
			m.valPick[k].learn(j, abs(n-g))
		}
		m.prior[k], m.last[k] = m.last[k], n
		return
	}
	if bounded {
		fits := func(limit float64) bool { return math.Abs(float64(n)-limit/bead) < 2 }
		if limit := m.roleCap[role]; !m.flag(c.capped, limit <= 0 || !fits(limit)) {
			m.num(c.capNum, n-round(limit/bead))
			m.roleCap[role] = float64(n) * bead
			return
		}
		hit := 0
		for hit < 4 && m.flag(c.capped+1+hit, !fits(m.caps[hit])) {
			hit++
		}
		limit := float64(n) * bead
		if hit < 4 {
			limit = m.caps[hit]
			m.num(c.capNum, n-round(limit/bead))
		}
		copy(m.caps[1:], m.caps[:min(hit, 3)])
		m.caps[0], m.roleCap[role] = limit, limit
		if hit < 4 {
			return
		}
	}
	m.num(c.valueNum+k*packNum, n-p)
}

func (m *movePacker) remember(r *moveRow, d [3]int, flow float32) {
	m.past[m.rows&(movePackHistory-1)] = packPast{
		x: int32(r.x), y: int32(r.y), z: int32(r.z), de: int32(r.de), flags: r.flags, feed: r.feed,
		width: r.width, height: r.height, line: r.line, mm3: r.mm3, state: r.state, flow: flow,
	}
	m.d[3], m.d[2], m.d[1], m.d[0] = m.d[2], m.d[1], m.d[0], d
	m.rows++
	if m.match >= 0 {
		m.match++
	}
	if m.shadow >= 0 {
		m.shadow++
	}
	if m.rows < 4 {
		return
	}
	hash := func(cut int) (h uint32) {
		for k := 2; k >= 0; k-- {
			h = (h ^ uint32(m.d[k][0]>>cut)) * 0x9e3779b1
			h = (h>>15 ^ h ^ uint32(m.d[k][1]>>cut)) * 0x85ebca77
		}
		return h
	}
	last := &m.sequences[hash(0)>>14]
	if m.match < 0 || m.matched == 0 {
		if j := m.held(int(*last)); j > 0 && j != m.match {
			m.match, m.matched, m.trail = j, 0, 7
		}
	}
	*last = int32(m.rows)
	if r.twin < 0 {
		last := &m.seqFuzzy[hash(7)>>15]
		if j := m.held(int(*last)); j > 0 && m.shadow < 0 {
			m.shadow, m.shadowMiss = j, 0
		}
		*last = int32(m.rows)
	}
}

func (m *moveTimer) motion(rows []moveRow) {
	c, base := &m.ctx, m.rows
	m.rows += len(rows)
	missed := 0
	for i := range rows {
		r, p := &rows[i], &m.plans[i]
		t := int(r.flags & 15)
		var twin, beside *packTimed
		if r.twin >= 0 {
			twin = &m.past[r.twin]
		}
		if r.near >= 0 {
			beside = &m.past[r.near]
		}
		took, cruise, ticks := 0.0, 0, 0
		if p.length > 0 {
			v0 := float64(m.v) / 100
			reach := float64(2 * p.accel * p.length)
			low, high := math.Sqrt(max(0, float64(v0*v0)-reach)), math.Sqrt(float64(v0*v0)+reach)
			guess := round(max(low, min(high, m.limits[i], p.speed)) * 100)
			plan, told, how := guess, 0, 0
			if twin != nil {
				told, how, ticks = int(twin.v), 1, int(twin.time)
				if abs(told-plan) > 1+plan/2000 {
					how = 2
					if m.twinPick.cost[1] < m.twinPick.cost[0] {
						guess, how = told, 3
					}
				}
			}
			off := r.v - guess
			if abs(off) <= 2+r.v/1000 {
				off = 0
			}
			nt := 0
			if i+1 < len(rows) {
				nt = int(rows[i+1].flags & 15)
			}
			m.num(c.speed+(((speedBucket(t)*4+speedBucket(nt))*2+missed)*4+how)*packNum, off)
			missed = one(off != 0)
			r.v = guess + off
			if how > 1 {
				m.twinPick.learn(0, abs(r.v-plan))
				m.twinPick.learn(1, abs(r.v-told))
			}
			v1 := float64(r.v) / 100
			top := p.top(v0, v1)
			at, n, time := packMotion(p, v0, v1, top, t >= 8)
			kind := 0
			if twin != nil {
				kind = 1 + one(twin.cruise > 0)
			}
			if m.flag(c.kind+kind*16+t, !r.fits(p, at, n) || n > 0 && math.Abs(r.cruise-top) >= 0.02+top*1e-3) {
				model := round(top * 100)
				if kind == 2 {
					model = int(twin.cruise)
				}
				if r.inner > 0 {
					top = r.cruise
				}
				cruise = max(round(top*100), 1)
				top = float64(cruise) / 100
				m.num(c.cruise+one(kind == 2)*packNum, cruise-model)
				at, n, time = packMotion(p, v0, v1, top, t >= 8)
				if r.inner > 0 {
					m.lift(p, v0, v1, top)
				}
				if m.flag(c.placed+one(kind == 2), !r.fits(p, at, n)) {
					m.num(c.inner, r.inner-n)
					for j := 0; j < r.inner; j++ {
						guess := 0
						if j < n {
							guess = round(at[j] * 250)
						}
						m.num(c.place+one(j < n)*packNum, round(r.along(p, j)*250)-guess)
					}
				}
			}
			took = time
		} else {
			m.num(c.idle+t*packNum, r.v-m.v)
			ticks = m.lastTime[t]
			if twin != nil {
				ticks = int(twin.time)
			}
		}
		took += float64(ticks) / 1e4
		late := m.late + r.time - took
		off := round(late * 1e4)
		if math.Abs(late) < 5e-4 && math.Abs(r.time-took) < 1.5e-4 {
			off = 0
		}
		m.late = late - float64(off)/1e4
		m.num(c.time+t*packNum, off)
		ticks += off
		if p.length == 0 {
			m.lastTime[t] = ticks
		}
		m.v = r.v
		for _, v := range r.clear[:r.inner] {
			none := m.clearIn == noClearance
			if m.flag(c.clearInSame+one(none)*16+t, v != m.clearIn) && (none || !m.flag(c.clearInNone, v == noClearance)) {
				m.num(c.clearInNum+one(none)*packNum, v-m.lastClearIn)
				m.lastClearIn = v
			}
			m.clearIn = v
		}
		v := r.clear[r.inner]
		m.clearance(v, t, twin, beside)
		m.past[(base+i)&(movePackHistory-1)] = packTimed{v: uint32(max(r.v, 0)), clear: int32(v), time: int32(ticks), cruise: int32(cruise)}
	}
}

func (m *moveTimer) clearance(v, t int, twin, beside *packTimed) {
	c, was := &m.ctx, m.clearEnd
	none := was == noClearance
	m.clearEnd = v
	if twin != nil && !m.flag(c.clearEndTwin+one(twin.clear == noClearance), v != int(twin.clear)) {
		if v != noClearance {
			m.priorClearEnd, m.lastClearEnd = m.lastClearEnd, v
		}
		return
	}
	if !m.flag(c.clearEndSame+one(none)*16+t, v != was) || !none && m.flag(c.clearEndNone, v == noClearance) {
		return
	}
	guess := [4]int{m.lastClearEnd, 2*m.lastClearEnd - m.priorClearEnd, m.lastClearEnd, m.lastClearEnd}
	if beside != nil && beside.clear != noClearance {
		guess[2] = int(beside.clear)
	}
	if twin != nil && twin.clear != noClearance {
		guess[3] = int(twin.clear)
	}
	sel, _ := m.clearPick.best(4)
	m.num(c.clearEndNum+(sel*2+one(none))*packNum, v-guess[sel])
	for k, g := range guess {
		m.clearPick.learn(k, abs(v-g))
	}
	m.priorClearEnd, m.lastClearEnd = m.lastClearEnd, v
}

type packTables struct {
	packCoder
	ctx struct {
		same, follow, recent, whole, num              int
		layerID, layerFirst, layerWhole, layerZ, meta int
	}
	recent [8]packRecent
}

func newPackTables() *packTables {
	m := &packTables{}
	m.contexts(func(at func(size int) int) {
		c := &m.ctx
		c.same, c.follow, c.recent, c.whole, c.num = at(64), at(8), at(8*64), at(8), at(8*packNum)
		c.layerID, c.layerFirst, c.layerWhole, c.layerZ, c.meta = at(packNum), at(packNum), at(1), at(packNum), at(256)
	})
	return m
}

func packDefHash(d *[8]uint32) (h uint32) {
	for k, v := range d {
		if k != 5 && k != 7 {
			h = (h>>15 ^ h ^ v) * 0x9e3779b1
		}
	}
	return h >> 16
}

func (m *packTables) states(defs [][8]uint32) {
	c := &m.ctx
	follows := make([]int32, 1<<16)
	var was, zero [8]uint32
	at := &follows[packDefHash(&zero)]
	for i := range defs {
		def, like, hits := &defs[i], was, 1
		if *at > 0 {
			like = defs[*at]
			like[5], hits = was[5], 3
		}
		*at = int32(i)
		for k, v := range def {
			if !m.flag(c.same+k*8+hits, v != like[k]) {
				hits |= 4
				continue
			}
			hits &^= 6
			if like[k] != was[k] && !m.flag(c.follow+k, v != was[k]) {
				continue
			}
			j := m.recent[k].take(v)
			m.tree(c.recent+k*64, 6, j)
			if j < 63 {
				continue
			}
			if k > 5 {
				m.num(c.num+k*packNum, int(int32(v-was[k])))
			} else if n, whole := packWhole(v, 1000, 1); m.flag(c.whole+k, whole) {
				p, _ := packWhole(was[k], 1000, 1)
				m.num(c.num+k*packNum, n-p)
			} else {
				m.raw(32, v)
			}
		}
		was = *def
		at = &follows[packDefHash(def)]
	}
}

func (m *packTables) tail(s *moveSource) error {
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
	return nil
}

func (m *movePlanner) score(rows []moveRow, most int) int {
	missed := 0
	for i := range rows {
		r, p := &rows[i], &m.plans[i]
		if p.length == 0 {
			m.v = r.v
			continue
		}
		v0 := float64(m.v) / 100
		reach := float64(2 * p.accel * p.length)
		low, high := math.Sqrt(max(0, float64(v0*v0)-reach)), math.Sqrt(float64(v0*v0)+reach)
		m.v = round(max(low, min(high, m.limits[i], p.speed)) * 100)
		if off := abs(r.v - m.v); off > 2+r.v/1000 {
			missed += bits.Len32(uint32(off))
			m.v = r.v
		}
		v1 := float64(m.v) / 100
		top := p.top(v0, v1)
		at, n, _ := packMotion(p, v0, v1, top, r.flags&15 >= 8)
		if !r.fits(p, at, n) || n > 0 && math.Abs(r.cruise-top) >= 0.02+top*1e-3 {
			missed += 8
			if r.inner > 0 {
				m.lift(p, v0, v1, float64(max(round(r.cruise*100), 1))/100)
			}
		}
		if missed >= most {
			break
		}
	}
	return missed
}

func packSmooth(rows []moveRow, defs [][8]uint32) int {
	var ratios []int
	for i := 1; i < len(rows); i++ {
		p, r := &rows[i-1], &rows[i]
		l := length(float64(r.x-p.x), float64(r.y-p.y), float64(r.z-p.z)) / 1000
		v0, v1, accel := float64(p.v)/100, float64(r.v)/100, float(defs[r.state][3])
		if r.inner == 2 && r.cruise < float(r.feed)-1 && l > 0.5 && accel > 0 {
			if ratio := (float64(r.cruise*r.cruise) - float64(0.5*(float64(v0*v0)+float64(v1*v1)))) / (l * accel); ratio > 0.05 && ratio < 1 {
				ratios = append(ratios, round(ratio*10000))
			}
		}
	}
	if len(ratios) < 16 {
		return 5000
	}
	slices.Sort(ratios)
	return ratios[len(ratios)/2]
}

func (s *moveSource) mode(f io.ReaderAt) (int, error) {
	n := min(s.moves, movePackBlock)
	s.seek(f, (s.moves-n)/2, n)
	rows, _, err := s.block(nil, n)
	if err != nil || len(rows) == 0 {
		return 0, err
	}
	best, fewest, smooth := 0, math.MaxInt, packSmooth(rows, s.defs)<<8
	p := newMovePlanner(0, s.defs)
	for _, mode := range planModes {
		if mode&planSmooth != 0 {
			mode |= smooth
		}
		p.shape(mode)
		p.planReach, p.v, p.lastX, p.lastY = planReach{jx: 9, zAccel: 1e9}, rows[0].v, 0, 0
		p.plan(rows, rows[0].x, rows[0].y, rows[0].z)
		if missed := p.score(rows, fewest); missed < fewest {
			best, fewest = mode, missed
		}
	}
	return best, nil
}

func (s *moveSource) seek(f io.ReaderAt, from, count int) {
	at := int64(movesHeaderMin) + int64(len(s.stateIDs))*32 + int64(from)*extMoveStride
	s.r.Reset(io.NewSectionReader(f, at, int64(count)*extMoveStride))
	s.have, s.left = 0, count
}

func (s *moveSource) fork() *moveSource {
	w := *s
	w.r, w.buf = bufio.NewReader(nil), make([]byte, movePackBlock*extMoveStride)
	return &w
}

func (s *moveSource) settle(f io.ReaderAt, at int) (int, error) {
	for k := at - 2; k <= at; k++ {
		s.seek(f, k-1, 1)
		if _, err := io.ReadFull(s.r, s.buf[:extMoveStride]); err != nil {
			return 0, err
		}
		if binary.LittleEndian.Uint32(s.buf[4:])&0x80 == 0 {
			return k, nil
		}
	}
	return at, nil
}

type packSegment struct {
	from, to    int
	lead, fresh bool
}

func (s *moveSource) segments(f io.ReaderAt) ([]packSegment, error) {
	var list []packSegment
	left := s.moves - movePackLead
	pieces := (left + movePackSegment - 1) / movePackSegment
	split := pieces > 1
	if pieces > movePackReaders {
		pieces *= 2
	}
	for from := 0; from < s.moves; {
		k := len(list)
		to, fresh := 0, false
		if k < len(movePackStart) {
			to = movePackStart[k]
		} else if k -= len(movePackStart) - 1; split {
			to, fresh = movePackLead+left*k/pieces, true
		} else {
			to = movePackLead + movePackPiece*k
		}
		if to+(to-from)/2 >= s.moves {
			to = s.moves
		} else {
			var err error
			if to, err = s.settle(f, to); err != nil {
				return nil, err
			}
		}
		list = append(list, packSegment{from, to, split && !fresh, fresh})
		from = to
	}
	return list, nil
}

type packWorker struct {
	*moveSource
	m    *movePacker
	t    *moveTimer
	rows []moveRow
}

func (w *packWorker) segment(f io.ReaderAt, seg packSegment, known *packLearned) ([]byte, error) {
	le := binary.LittleEndian
	from, to := seg.from, seg.to
	out := make([]byte, 16, 16+packSeed+(to-from)/8)
	if seg.fresh {
		w.seek(f, from-1, 1)
		rows, _, err := w.block(w.rows, 1)
		if err != nil {
			return nil, err
		}
		was, clear := rows[0], rows[0].clear[0]
		for _, v := range [packSeed / 4]uint32{was.line, was.flags, was.layer, was.state, was.feed, was.width, was.height, was.mm3,
			uint32(was.x), uint32(was.y), uint32(was.z), uint32(was.de), uint32(was.v), uint32(clear)} {
			out = le.AppendUint32(out, v)
		}
		w.m.learn(w.t, known)
		w.m.begin(&was, was.state+1)
		w.t.begin(was.v, clear)
		w.rows = rows
	}
	w.seek(f, from, to-from)
	blocks := 0
	for done := from; done < to; blocks++ {
		rows, n, err := w.block(w.rows, movePackBlock)
		if err != nil {
			return nil, err
		}
		x, y, z := w.m.prev.x, w.m.prev.y, w.m.prev.z
		w.m.start()
		for i := range rows {
			w.m.geometry(&rows[i])
		}
		w.t.rangeCoder = w.m.rangeCoder
		w.t.plan(rows, x, y, z)
		w.t.motion(rows)
		out = append(out, w.t.frame(n, len(rows))...)
		w.m.out, w.rows = w.t.out, rows
		done += n
	}
	le.PutUint32(out[0:], uint32(from))
	le.PutUint32(out[4:], uint32(to-from))
	le.PutUint32(out[8:], uint32(blocks|one(seg.lead)<<30|one(seg.fresh)<<31))
	le.PutUint32(out[12:], uint32(len(out)-16))
	return out, nil
}

func encodeMovePack(src io.Reader, dst io.Writer, flush func() error) error {
	f, ok := src.(io.ReaderAt)
	if !ok {
		return errUnpackable
	}
	s, err := openMoveSource(src, packGridV2)
	if err != nil {
		return err
	}
	mode, err := s.mode(f)
	if err != nil {
		return err
	}
	segments, err := s.segments(f)
	if err != nil {
		return err
	}
	le := binary.LittleEndian
	copy(s.head, movePackMagic)
	le.PutUint32(s.head[40:], uint32(len(s.defs)))
	le.PutUint32(s.head[56:], movePackBlock)
	le.PutUint32(s.head[60:], uint32(mode))
	tables := newPackTables()
	tables.states(s.defs)
	if err := writeAll(dst, append(s.head, tables.frame(len(s.defs), 0)...)); err != nil {
		return err
	}
	w := &packWorker{moveSource: s, m: newMovePacker(), t: newMoveTimer(mode, s.defs)}
	send := func(b []byte) error {
		if err := writeAll(dst, b); err != nil {
			return err
		}
		return flush()
	}
	for i, seg := range segments {
		if seg.fresh {
			if err := w.spread(f, segments[i:], send); err != nil {
				return err
			}
			break
		}
		out, err := w.segment(f, seg, nil)
		if err != nil {
			return err
		}
		if err := send(out); err != nil {
			return err
		}
	}
	s.seek(f, s.moves, (s.layers*16+s.meta+extMoveStride-1)/extMoveStride)
	tables.start()
	if err := tables.tail(s); err != nil {
		return err
	}
	return send(tables.frame(s.layers, s.meta))
}

type packResult struct {
	out []byte
	err error
}

func (w *packWorker) attempt(f io.ReaderAt, seg packSegment, known *packLearned) (r packResult) {
	defer packRecover(&r.err)
	r.out, r.err = w.segment(f, seg, known)
	return r
}

func (w *packWorker) spread(f io.ReaderAt, segments []packSegment, send func([]byte) error) error {
	known := w.m.teach(w.t)
	results := make([]chan packResult, len(segments))
	for i := range results {
		results[i] = make(chan packResult, 1)
	}
	var next atomic.Int64
	var work sync.WaitGroup
	defer work.Wait()
	defer next.Store(int64(len(results)))
	sources := []*moveSource{w.moveSource}
	for len(sources) < min(runtime.GOMAXPROCS(0), movePackWorkers, len(results)) {
		sources = append(sources, w.fork())
	}
	for k, src := range sources {
		work.Add(1)
		go func() {
			defer work.Done()
			w := w
			if k > 0 {
				w = &packWorker{moveSource: src, m: newMovePacker(), t: newMoveTimer(w.t.mode, src.defs)}
			}
			for i := next.Add(1) - 1; i < int64(len(results)); i = next.Add(1) - 1 {
				results[i] <- w.attempt(f, segments[i], known)
			}
		}()
	}
	for _, r := range results {
		done := <-r
		if done.err != nil {
			return done.err
		}
		if err := send(done.out); err != nil {
			return err
		}
	}
	return nil
}
