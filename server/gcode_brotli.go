package main

import (
	"encoding/binary"
	"math"
	"math/bits"
	"sort"
)

const (
	gcodeDPWindow   = 32 << 10
	gcodeMetaBlock  = 512 << 10
	gcodeHash6Bits  = 16
	gcodeHash6Size  = 1 << gcodeHash6Bits
	gcodeHash4Bits  = 15
	gcodeHash4Size  = 1 << gcodeHash4Bits
	gcodeNDirect    = 16
	gcodeNPostfix   = 1
	gcodeDistAlpha  = 16 + gcodeNDirect + (48 << gcodeNPostfix)
	gcodeDistBits   = 7
	gcodeLitTrees   = 6
	gcodeMatchBase  = 144
)

type gcodeSlot struct {
	off int32
	val uint32
}

type gcodeArrival struct {
	cost uint32
	len  uint32
	dist uint32
}

type gcodeMatch struct {
	unmatched uint32
	length    uint32
	dist      uint32
}

type gcodeDistCode struct {
	sym   uint16
	nbits uint8
	extra uint32
}

type gcodeBitWriter struct {
	dst   []byte
	bits  uint64
	nbits uint
}

func (w *gcodeBitWriter) writeBits(nb uint, v uint64) {
	w.bits |= v << w.nbits
	w.nbits += nb
	if w.nbits >= 32 {
		b := w.bits
		w.bits >>= 32
		w.nbits -= 32
		w.dst = append(w.dst, byte(b), byte(b>>8), byte(b>>16), byte(b>>24))
	}
}

func (w *gcodeBitWriter) align() {
	for w.nbits != 0 {
		w.dst = append(w.dst, byte(w.bits))
		w.bits >>= 8
		if w.nbits > 8 {
			w.nbits -= 8
		} else {
			w.nbits = 0
		}
	}
	w.bits = 0
}

type gcodeHuffNode struct {
	freq  uint64
	sym   int16
	left  int16
	right int16
}

type gcodeHuffScratch struct {
	active   [704]int
	nodes    [1408]gcodeHuffNode
	q1       [704]int
	q2       [704]int
	rleSyms  [1408]uint8
	rleExtra [1408]uint8
	rleBits  [1408]uint8
}

var (
	gcodeCtxMap  [64]uint8
	gcodeDistLut [33]uint32
	gcodeInsBase = [24]uint32{0, 1, 2, 3, 4, 5, 6, 8, 10, 14, 18, 26, 34, 50, 66, 98, 130, 194, 322, 578, 1090, 2114, 6210, 22594}
	gcodeInsExt  = [24]uint{0, 0, 0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 7, 8, 9, 10, 12, 14, 24}
	gcodeCpyBase = [24]uint32{2, 3, 4, 5, 6, 7, 8, 9, 10, 12, 14, 18, 22, 30, 38, 54, 70, 102, 134, 198, 326, 582, 1094, 2118}
	gcodeCpyExt  = [24]uint{0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 7, 8, 9, 10, 24}
	gcodeCLOrder = [18]int{1, 2, 3, 4, 0, 5, 17, 6, 16, 7, 8, 9, 10, 11, 12, 13, 14, 15}
	gcodeCmdBase = [3][3]uint16{{128, 192, 384}, {256, 320, 512}, {448, 576, 640}}
)

func init() {
	for i := range gcodeDistLut {
		gcodeDistLut[i] = uint32(i) * 16
	}
	for c := range gcodeCtxMap {
		gcodeCtxMap[c] = 5
	}
	for b := byte('0'); b <= '9'; b++ {
		gcodeCtxMap[b&63] = 0
	}
	gcodeCtxMap['.'&63] = 1
	gcodeCtxMap['-'&63] = 1
	gcodeCtxMap[' '&63] = 2
	for _, b := range []byte{'X', 'Y', 'Z', 'E', 'F', 'I', 'J', 'G', 'M', 'S', 'P', 'T'} {
		gcodeCtxMap[b&63] = 3
	}
	gcodeCtxMap['\n'&63] = 4
	gcodeCtxMap['\r'&63] = 4
}

type gcodeEncoder struct {
	table6a   [gcodeHash6Size]gcodeSlot
	table6b   [gcodeHash6Size]gcodeSlot
	table4    [gcodeHash4Size]gcodeSlot
	arr       [gcodeDPWindow]gcodeArrival
	winMatch  []gcodeMatch
	matches   []gcodeMatch
	distCodes []gcodeDistCode
	huff      gcodeHuffScratch
}

func (e *gcodeEncoder) findRange(src []byte, from, to, maxDist int, byteCost *[256]uint32) []gcodeMatch {
	dst := e.matches[:0]
	t6a := &e.table6a
	t6b := &e.table6b
	t4 := &e.table4

	for base := from; base < to; base += gcodeDPWindow {
		wlen := min(gcodeDPWindow, to-base)
		arr := e.arr[:wlen]
		clear(arr)
		endW := base + wlen
		limit := endW - 8
		nextOverlap := base

		for i := base; i < endW; i++ {
			li := i - base
			var arrived gcodeArrival
			if li > 0 {
				arrived = arr[li-1]
			}
			unmatched := 0
			if arrived.dist == 0 {
				unmatched = int(arrived.len)
			}
			prevDist := 0
			if unmatched != 0 && li-unmatched > 0 {
				prevDist = int(arr[li-1-unmatched].dist)
			}

			litCost := arrived.cost + byteCost[src[i]]
			if arr[li].cost == 0 || litCost < arr[li].cost {
				arr[li] = gcodeArrival{cost: litCost, len: uint32(unmatched + 1)}
			}

			if i > limit {
				continue
			}

			cv := binary.LittleEndian.Uint64(src[i:])
			cv32 := uint32(cv)
			h6 := uint32(((cv << 16) * 227718039650203) >> (64 - gcodeHash6Bits))
			c6a := t6a[h6]
			c6b := t6b[h6]
			t6b[h6] = c6a
			t6a[h6] = gcodeSlot{off: int32(i), val: cv32}

			h4 := uint32((cv32 * 0x1e35a7bd) >> (32 - gcodeHash4Bits))
			c4 := t4[h4]
			t4[h4] = gcodeSlot{off: int32(i), val: cv32}

			if prevDist != 0 && li+3 < wlen && prevDist != int(arr[li+3].dist) {
				rep := i - prevDist
				if rep >= 0 && binary.LittleEndian.Uint32(src[rep:]) == cv32 {
					a, b := rep+4, i+4
					for b+8 <= endW {
						x := binary.LittleEndian.Uint64(src[a:]) ^ binary.LittleEndian.Uint64(src[b:])
						if x != 0 {
							b += bits.TrailingZeros64(x) >> 3
							goto repDone
						}
						a += 8
						b += 8
					}
					for b < endW && src[a] == src[b] {
						a++
						b++
					}
				repDone:
					cost := arrived.cost + gcodeMatchBase + uint32(bits.Len(uint(unmatched)))*16
					for j := b - base - 1; j >= li+2; j-- {
						if arr[j].cost != 0 && arr[j].cost <= cost {
							break
						}
						arr[j] = gcodeArrival{cost: cost, len: uint32(j - li + 1), dist: uint32(prevDist)}
					}
				}
			}

			if unmatched > 0 || i >= nextOverlap || arr[li].dist == 0 {
				cands := [3]gcodeSlot{c6a, c6b, c4}
				for ci := 0; ci < 3; ci++ {
					cand := cands[ci]
					if cand.val != cv32 {
						continue
					}
					off := int(cand.off)
					dist := i - off
					if dist <= 0 || dist >= maxDist {
						continue
					}
					if ci > 0 && off == int(cands[0].off) {
						continue
					}
					if ci == 2 && off == int(cands[1].off) {
						continue
					}
					if binary.LittleEndian.Uint32(src[off:]) != cv32 {
						continue
					}
					a, b := off+4, i+4
					for b+8 <= endW {
						x := binary.LittleEndian.Uint64(src[a:]) ^ binary.LittleEndian.Uint64(src[b:])
						if x != 0 {
							b += bits.TrailingZeros64(x) >> 3
							goto extDone
						}
						a += 8
						b += 8
					}
					for b < endW && src[a] == src[b] {
						a++
						b++
					}
				extDone:
					start := i
					for start > base && off > 0 && src[start-1] == src[off-1] {
						start--
						off--
					}
					dc := gcodeDistLut[bits.Len(uint(dist))]
					ls := start - base
					if start == i {
						cost := arrived.cost + gcodeMatchBase + uint32(bits.Len(uint(unmatched)))*16 + dc
						for j := b - base - 1; j >= li+2; j-- {
							if arr[j].cost != 0 && arr[j].cost <= cost {
								break
							}
							arr[j] = gcodeArrival{cost: cost, len: uint32(j - li + 1), dist: uint32(dist)}
						}
					} else {
						var sc uint32
						if ls > 0 {
							sc = arr[ls-1].cost
						}
						u2 := max(unmatched-(i-start), 0)
						cost1 := sc + gcodeMatchBase + uint32(bits.Len(uint(u2)))*16 + dc
						for j := b - base - 1; j >= ls+2; j-- {
							if arr[j].cost != 0 && arr[j].cost <= cost1 {
								break
							}
							arr[j] = gcodeArrival{cost: cost1, len: uint32(j - ls + 1), dist: uint32(dist)}
						}
						cost2 := arrived.cost + gcodeMatchBase + uint32(bits.Len(uint(unmatched)))*16 + dc
						for j := b - base - 1; j >= li+2; j-- {
							if arr[j].cost != 0 && arr[j].cost <= cost2 {
								break
							}
							arr[j] = gcodeArrival{cost: cost2, len: uint32(j - li + 1), dist: uint32(dist)}
						}
					}
					if start+1 > nextOverlap {
						nextOverlap = start + 1
					}
					if b-4 > nextOverlap {
						nextOverlap = b - 4
					}
				}
			}
		}

		wm := e.winMatch[:0]
		for li := wlen - 1; li >= 0; {
			a := arr[li]
			if a.dist > 0 {
				wm = append(wm, gcodeMatch{length: a.len, dist: a.dist})
				li -= int(a.len)
			} else {
				if len(wm) == 0 {
					wm = append(wm, gcodeMatch{})
				}
				wm[len(wm)-1].unmatched = a.len
				li -= int(a.len)
			}
		}
		e.winMatch = wm
		for l, r := 0, len(wm)-1; l < r; l, r = l+1, r-1 {
			wm[l], wm[r] = wm[r], wm[l]
		}
		if len(dst) > 0 && dst[len(dst)-1].length == 0 && len(wm) > 0 {
			wm[0].unmatched += dst[len(dst)-1].unmatched
			dst = dst[:len(dst)-1]
		}
		dst = append(dst, wm...)
	}
	e.matches = dst
	return dst
}

func gcodeInsCode(v uint32) uint16 {
	if v < 6 {
		return uint16(v)
	}
	if v < 130 {
		n := uint32(bits.Len32(v-2) - 2)
		return uint16((n << 1) + ((v - 2) >> n) + 2)
	}
	if v < 2114 {
		return uint16(bits.Len32(v-66) + 9)
	}
	if v < 6210 {
		return 21
	}
	if v < 22594 {
		return 22
	}
	return 23
}

func gcodeCpyCode(v uint32) uint16 {
	if v < 10 {
		return uint16(v - 2)
	}
	if v < 134 {
		n := uint32(bits.Len32(v-6) - 2)
		return uint16((n << 1) + ((v - 6) >> n) + 4)
	}
	if v < 2118 {
		return uint16(bits.Len32(v-70) + 11)
	}
	return 23
}

func gcodeCmdCode(ins, cpy uint16, zeroDist bool) uint16 {
	low := (cpy & 7) | ((ins & 7) << 3)
	if zeroDist && ins < 8 && cpy < 16 {
		if cpy < 8 {
			return low
		}
		return low + 64
	}
	return gcodeCmdBase[ins>>3][cpy>>3] + low
}

func (s *gcodeHuffScratch) build(hist []uint32, maxDepth int, depths []byte, codes []uint16) (count int, syms [4]int) {
	active := s.active[:0]
	for i, c := range hist {
		depths[i] = 0
		if c > 0 {
			if count < 4 {
				syms[count] = i
			}
			count++
			active = append(active, i)
		}
	}
	if count <= 1 {
		if count == 1 {
			depths[syms[0]] = 0
			codes[syms[0]] = 0
		}
		return
	}
	if count == 2 {
		depths[syms[0]], codes[syms[0]] = 1, 0
		depths[syms[1]], codes[syms[1]] = 1, 1
		return
	}

	for boost := uint32(0); ; boost = max(boost*2, 1) {
		nodes := s.nodes[:0]
		for _, sym := range active {
			f := uint64(hist[sym])
			if f < uint64(boost) {
				f = uint64(boost)
			}
			nodes = append(nodes, gcodeHuffNode{freq: f, sym: int16(sym), left: -1, right: -1})
		}
		sort.Slice(nodes, func(i, j int) bool {
			if nodes[i].freq != nodes[j].freq {
				return nodes[i].freq < nodes[j].freq
			}
			return nodes[i].sym < nodes[j].sym
		})
		q1 := s.q1[:len(nodes)]
		for i := range nodes {
			q1[i] = i
		}
		q2 := s.q2[:0]
		h1, h2 := 0, 0
		for (len(q1)-h1)+(len(q2)-h2) > 1 {
			var a, b int
			if h1 < len(q1) && (h2 >= len(q2) || nodes[q1[h1]].freq <= nodes[q2[h2]].freq) {
				a = q1[h1]
				h1++
			} else {
				a = q2[h2]
				h2++
			}
			if h1 < len(q1) && (h2 >= len(q2) || nodes[q1[h1]].freq <= nodes[q2[h2]].freq) {
				b = q1[h1]
				h1++
			} else {
				b = q2[h2]
				h2++
			}
			idx := len(nodes)
			nodes = append(nodes, gcodeHuffNode{freq: nodes[a].freq + nodes[b].freq, sym: -1, left: int16(a), right: int16(b)})
			q2 = append(q2, idx)
		}
		var root int
		if h1 < len(q1) {
			root = q1[h1]
		} else {
			root = q2[h2]
		}
		maxD := 0
		var stack [128]struct {
			idx int
			d   int
		}
		sp := 1
		stack[0] = struct {
			idx int
			d   int
		}{root, 0}
		for sp > 0 {
			sp--
			cur := stack[sp]
			nd := nodes[cur.idx]
			if nd.sym >= 0 {
				depths[nd.sym] = byte(cur.d)
				if cur.d > maxD {
					maxD = cur.d
				}
				continue
			}
			stack[sp] = struct {
				idx int
				d   int
			}{int(nd.right), cur.d + 1}
			sp++
			stack[sp] = struct {
				idx int
				d   int
			}{int(nd.left), cur.d + 1}
			sp++
		}
		if maxD <= maxDepth {
			break
		}
	}

	var blCount [16]uint16
	for _, sym := range active {
		blCount[depths[sym]]++
	}
	var nextCode [16]uint16
	var code uint16
	for b := 1; b <= maxDepth; b++ {
		code = (code + blCount[b-1]) << 1
		nextCode[b] = code
	}
	for _, sym := range active {
		d := depths[sym]
		codes[sym] = bits.Reverse16(nextCode[d]) >> (16 - d)
		nextCode[d]++
	}
	return
}

func (s *gcodeHuffScratch) writeTree(bw *gcodeBitWriter, hist []uint32, alphaBits uint, maxDepth int, depths []byte, codes []uint16) {
	count, syms := s.build(hist, maxDepth, depths, codes)
	if count <= 1 {
		bw.writeBits(2, 1)
		bw.writeBits(2, 0)
		bw.writeBits(alphaBits, uint64(syms[0]))
		depths[syms[0]] = 0
		codes[syms[0]] = 0
		return
	}
	if count <= 4 {
		bw.writeBits(2, 1)
		bw.writeBits(2, uint64(count-1))
		switch count {
		case 2:
			if syms[0] > syms[1] {
				syms[0], syms[1] = syms[1], syms[0]
			}
			bw.writeBits(alphaBits, uint64(syms[0]))
			bw.writeBits(alphaBits, uint64(syms[1]))
			depths[syms[0]], codes[syms[0]] = 1, 0
			depths[syms[1]], codes[syms[1]] = 1, 1
		case 3:
			best := 0
			for i := 1; i < 3; i++ {
				if hist[syms[i]] > hist[syms[best]] {
					best = i
				}
			}
			syms[0], syms[best] = syms[best], syms[0]
			if syms[1] > syms[2] {
				syms[1], syms[2] = syms[2], syms[1]
			}
			bw.writeBits(alphaBits, uint64(syms[0]))
			bw.writeBits(alphaBits, uint64(syms[1]))
			bw.writeBits(alphaBits, uint64(syms[2]))
			depths[syms[0]], codes[syms[0]] = 1, 0
			depths[syms[1]], codes[syms[1]] = 2, 1
			depths[syms[2]], codes[syms[2]] = 2, 3
		case 4:
			s4 := syms[:4]
			sort.Ints(s4)
			for _, sym := range s4 {
				bw.writeBits(alphaBits, uint64(sym))
			}
			bw.writeBits(1, 0)
			depths[s4[0]], codes[s4[0]] = 2, 0
			depths[s4[1]], codes[s4[1]] = 2, 2
			depths[s4[2]], codes[s4[2]] = 2, 1
			depths[s4[3]], codes[s4[3]] = 2, 3
		}
		return
	}

	n := len(hist)
	for n > 0 && depths[n-1] == 0 {
		n--
	}
	rleSyms := s.rleSyms[:0]
	rleExtra := s.rleExtra[:0]
	rleBits := s.rleBits[:0]
	prevNonZero := byte(8)
	for i := 0; i < n; {
		d := depths[i]
		run := 1
		for i+run < n && depths[i+run] == d {
			run++
		}
		origRun := run
		if d == 0 && run >= 3 {
			if run == 11 {
				rleSyms = append(rleSyms, 0)
				rleExtra = append(rleExtra, 0)
				rleBits = append(rleBits, 0)
				run--
			}
			start := len(rleSyms)
			run -= 3
			for {
				rleSyms = append(rleSyms, 17)
				rleExtra = append(rleExtra, uint8(run&7))
				rleBits = append(rleBits, 3)
				run >>= 3
				if run == 0 {
					break
				}
				run--
			}
			for l, r := start, len(rleSyms)-1; l < r; l, r = l+1, r-1 {
				rleSyms[l], rleSyms[r] = rleSyms[r], rleSyms[l]
				rleExtra[l], rleExtra[r] = rleExtra[r], rleExtra[l]
				rleBits[l], rleBits[r] = rleBits[r], rleBits[l]
			}
		} else if d != 0 && d == prevNonZero && run >= 3 {
			if run == 7 {
				rleSyms = append(rleSyms, d)
				rleExtra = append(rleExtra, 0)
				rleBits = append(rleBits, 0)
				run--
			}
			start := len(rleSyms)
			run -= 3
			for {
				rleSyms = append(rleSyms, 16)
				rleExtra = append(rleExtra, uint8(run&3))
				rleBits = append(rleBits, 2)
				run >>= 2
				if run == 0 {
					break
				}
				run--
			}
			for l, r := start, len(rleSyms)-1; l < r; l, r = l+1, r-1 {
				rleSyms[l], rleSyms[r] = rleSyms[r], rleSyms[l]
				rleExtra[l], rleExtra[r] = rleExtra[r], rleExtra[l]
				rleBits[l], rleBits[r] = rleBits[r], rleBits[l]
			}
		} else {
			for k := 0; k < run; k++ {
				rleSyms = append(rleSyms, d)
				rleExtra = append(rleExtra, 0)
				rleBits = append(rleBits, 0)
			}
			if d != 0 {
				prevNonZero = d
			}
		}
		i += origRun
	}

	var clHist [18]uint32
	for _, sym := range rleSyms {
		clHist[sym]++
	}
	var clDepths [18]byte
	var clCodes [18]uint16
	clCount, _ := s.build(clHist[:], 5, clDepths[:], clCodes[:])
	if clCount == 1 {
		for i := range clHist {
			if clHist[i] > 0 {
				clDepths[i] = 1
				clCodes[i] = 0
			}
		}
	}

	bw.writeBits(2, 0)
	space := 32
	for _, sym := range gcodeCLOrder {
		d := clDepths[sym]
		switch d {
		case 0:
			bw.writeBits(2, 0)
		case 1:
			bw.writeBits(4, 7)
		case 2:
			bw.writeBits(3, 3)
		case 3:
			bw.writeBits(2, 2)
		case 4:
			bw.writeBits(2, 1)
		case 5:
			bw.writeBits(4, 15)
		}
		if d > 0 {
			space -= 32 >> d
			if space <= 0 {
				break
			}
		}
	}
	for i, sym := range rleSyms {
		if clCount > 1 {
			bw.writeBits(uint(clDepths[sym]), uint64(clCodes[sym]))
		}
		if rleBits[i] > 0 {
			bw.writeBits(uint(rleBits[i]), uint64(rleExtra[i]))
		}
	}
}

func writeUncompressedBlock(bw *gcodeBitWriter, src []byte) {
	mlen := uint32(len(src))
	bw.writeBits(1, 0)
	mnibbles := uint(4)
	if mlen > 1<<16 {
		mnibbles = 5
	}
	if mlen > 1<<20 {
		mnibbles = 6
	}
	bw.writeBits(2, uint64(mnibbles-4))
	bw.writeBits(mnibbles*4, uint64(mlen-1))
	bw.writeBits(1, 1)
	bw.align()
	bw.dst = append(bw.dst, src...)
}

func (e *gcodeEncoder) encodeMetaBlock(bw *gcodeBitWriter, body []byte, matches []gcodeMatch, initPrev byte) {
	mlen := uint32(len(body))
	bw.writeBits(1, 0)
	mnibbles := uint(4)
	if mlen > 1<<16 {
		mnibbles = 5
	}
	if mlen > 1<<20 {
		mnibbles = 6
	}
	bw.writeBits(2, uint64(mnibbles-4))
	bw.writeBits(mnibbles*4, uint64(mlen-1))
	bw.writeBits(1, 0)
	bw.writeBits(3, 0)
	bw.writeBits(2, gcodeNPostfix)
	bw.writeBits(4, gcodeNDirect>>gcodeNPostfix)
	bw.writeBits(2, 0)

	bw.writeBits(1, 1)
	bw.writeBits(3, 2)
	bw.writeBits(2, 1)
	bw.writeBits(1, 0)
	var cmHist [gcodeLitTrees]uint32
	for _, v := range gcodeCtxMap {
		cmHist[v]++
	}
	var cmDepth [gcodeLitTrees]byte
	var cmCode [gcodeLitTrees]uint16
	e.huff.writeTree(bw, cmHist[:], 3, 5, cmDepth[:], cmCode[:])
	for _, v := range gcodeCtxMap {
		bw.writeBits(uint(cmDepth[v]), uint64(cmCode[v]))
	}
	bw.writeBits(1, 0)
	bw.writeBits(1, 0)

	if cap(e.distCodes) < len(matches) {
		e.distCodes = make([]gcodeDistCode, len(matches))
	} else {
		e.distCodes = e.distCodes[:len(matches)]
	}
	distCodes := e.distCodes

	var litHists [gcodeLitTrees][256]uint32
	var cmdHist [704]uint32
	var distHist [gcodeDistAlpha]uint32

	d := [4]int{-10, -10, -10, -10}
	pos := 0
	prevByte := initPrev
	const postfixMask = (1 << gcodeNPostfix) - 1
	for i, m := range matches {
		if m.unmatched > 0 {
			for _, c := range body[pos : pos+int(m.unmatched)] {
				litHists[gcodeCtxMap[prevByte&63]][c]++
				prevByte = c
			}
		}
		insC := gcodeInsCode(m.unmatched)
		cpyLen := m.length
		if cpyLen == 0 {
			cpyLen = 4
		}
		cpyC := gcodeCpyCode(cpyLen)
		samePrev := i > 0 && m.length > 0 && m.dist == matches[i-1].dist
		cmd := gcodeCmdCode(insC, cpyC, samePrev)
		cmdHist[cmd]++

		if cmd >= 128 && m.length != 0 {
			var dc gcodeDistCode
			dist := int(m.dist)
			switch dist {
			case d[3]:
				dc.sym = 0
			case d[2]:
				dc.sym = 1
			case d[1]:
				dc.sym = 2
			case d[0]:
				dc.sym = 3
			case d[3] - 1:
				dc.sym = 4
			case d[3] + 1:
				dc.sym = 5
			case d[3] - 2:
				dc.sym = 6
			case d[3] + 2:
				dc.sym = 7
			case d[3] - 3:
				dc.sym = 8
			case d[3] + 3:
				dc.sym = 9
			default:
				if dist <= gcodeNDirect {
					dc.sym = uint16(15 + dist)
				} else {
					dd := dist - gcodeNDirect - 1
					postfix := dd & postfixMask
					dd >>= gcodeNPostfix
					dd += 4
					nb := uint(bits.Len(uint(dd)) - 2)
					hcode := (dd >> nb) & 1
					extra := dd - ((2 + hcode) << nb)
					sym := 16 + gcodeNDirect + ((2*(int(nb)-1) + hcode) << gcodeNPostfix) + postfix
					dc = gcodeDistCode{sym: uint16(sym), nbits: uint8(nb), extra: uint32(extra)}
				}
			}
			distCodes[i] = dc
			distHist[dc.sym]++
			if dc.sym != 0 {
				d[0], d[1], d[2], d[3] = d[1], d[2], d[3], dist
			}
		}
		pos += int(m.unmatched + m.length)
		if m.length > 0 {
			prevByte = body[pos-1]
		}
	}

	var litDepths [gcodeLitTrees][256]byte
	var litCodes [gcodeLitTrees][256]uint16
	for tr := range gcodeLitTrees {
		e.huff.writeTree(bw, litHists[tr][:], 8, 15, litDepths[tr][:], litCodes[tr][:])
	}
	var cmdDepths [704]byte
	var cmdCodes [704]uint16
	e.huff.writeTree(bw, cmdHist[:], 10, 15, cmdDepths[:], cmdCodes[:])
	var distDepths [gcodeDistAlpha]byte
	var distC [gcodeDistAlpha]uint16
	e.huff.writeTree(bw, distHist[:], gcodeDistBits, 15, distDepths[:], distC[:])

	pos = 0
	prevByte = initPrev
	for i, m := range matches {
		insC := gcodeInsCode(m.unmatched)
		cpyLen := m.length
		if cpyLen == 0 {
			cpyLen = 4
		}
		cpyC := gcodeCpyCode(cpyLen)
		samePrev := i > 0 && m.length > 0 && m.dist == matches[i-1].dist
		cmd := gcodeCmdCode(insC, cpyC, samePrev)
		bw.writeBits(uint(cmdDepths[cmd]), uint64(cmdCodes[cmd]))
		if gcodeInsExt[insC] > 0 {
			bw.writeBits(gcodeInsExt[insC], uint64(m.unmatched-gcodeInsBase[insC]))
		}
		if gcodeCpyExt[cpyC] > 0 {
			bw.writeBits(gcodeCpyExt[cpyC], uint64(cpyLen-gcodeCpyBase[cpyC]))
		}
		if m.unmatched > 0 {
			for _, c := range body[pos : pos+int(m.unmatched)] {
				tr := gcodeCtxMap[prevByte&63]
				bw.writeBits(uint(litDepths[tr][c]), uint64(litCodes[tr][c]))
				prevByte = c
			}
		}
		if cmd >= 128 && m.length != 0 {
			dc := distCodes[i]
			bw.writeBits(uint(distDepths[dc.sym]), uint64(distC[dc.sym]))
			if dc.nbits > 0 {
				bw.writeBits(uint(dc.nbits), uint64(dc.extra))
			}
		}
		pos += int(m.unmatched + m.length)
		if m.length > 0 {
			prevByte = body[pos-1]
		}
	}
}

func (e *gcodeEncoder) encodeChunk(dst []byte, src []byte, maxDist int) []byte {
	n := len(src)
	if n == 0 {
		return dst
	}
	var bw gcodeBitWriter
	bw.dst = dst
	if n < 16 {
		writeUncompressedBlock(&bw, src)
		return bw.dst
	}
	clear(e.table6a[:])
	clear(e.table6b[:])
	clear(e.table4[:])

	var hist [256]uint32
	for _, b := range src {
		hist[b]++
	}
	var byteCost [256]uint32
	logN := math.Log2(float64(n))
	for b, c := range hist {
		if c == 0 {
			byteCost[b] = 128
			continue
		}
		cost := logN - math.Log2(float64(c))
		if cost < 1 {
			cost = 1
		}
		byteCost[b] = uint32(cost * 16)
	}

	startLen := len(dst)
	writeUncompressedBlock(&bw, src[:1])
	for off := 1; off < n; {
		end := min(off+gcodeMetaBlock, n)
		matches := e.findRange(src, off, end, maxDist, &byteCost)
		e.encodeMetaBlock(&bw, src[off:end], matches, src[off-1])
		off = end
	}
	bw.writeBits(6, 6)
	bw.align()
	if len(bw.dst)-startLen >= n+8 {
		bw = gcodeBitWriter{dst: dst[:startLen]}
		writeUncompressedBlock(&bw, src)
	}
	return bw.dst
}
