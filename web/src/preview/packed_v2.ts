import { type Header, type LayerRec, type MoveChunk } from './format';
import { BEAD_CORNER, HISTORY, KEYS, MAX_ROWS, NONE, PackedBase, Recent, SMOOTH, START_AREA, bitLength, cellOf, extrusion, length, round, toBits, toFloat, whole } from './packed_base';

const NUM = 88, SEED = 56, LEAD = 0x40000000, FRESH = 0x80000000, RING = HISTORY * 16 - 1;

const C = (() => {
  let total = 0;
  const at = (size: number) => (total += size) - size;
  return {
    match: at(64), flags: at(256 * 64 + 256), tool: at(16), major: at(13 * 16 * NUM), minor: at(7 * 16 * 4 * NUM), z: at(7 * 16 * 2 * NUM),
    layer: at(2 * NUM), line: at(4 * 64 * NUM), stateSame: at(128), stateTwin: at(6), stateKey: at(2), stateNew: at(2), stateRecent: at(64), stateFar: at(NUM),
    valueSame: at(3 * 256), valueNear: at(6), valueOld: at(6), valueRecent: at(3 * 2 * 64), valueWhole: at(3), valueNum: at(3 * NUM),
    capped: at(5), capNum: at(NUM), deMatch: at(17 * NUM), de: at(16 * NUM), wipe: at(2 * NUM),
    retract: at(256 * 64), retractNum: at(16 * NUM), flow: at(32), flowSkew: at(NUM), flowKept: at(16), flowRecent: at(64),
    speed: at(128 * NUM), idle: at(16 * NUM), kind: at(48), cruise: at(2 * NUM), placed: at(2), inner: at(NUM), place: at(2 * NUM),
    time: at(16 * NUM), clearInSame: at(32), clearInNone: at(1), clearInNum: at(2 * NUM),
    clearEndSame: at(32), clearEndNone: at(1), clearEndTwin: at(2), clearEndNum: at(8 * NUM),
    defSame: at(64), defFollow: at(8), defRecent: at(8 * 64), defWhole: at(8), defNum: at(8 * NUM),
    layerID: at(NUM), layerFirst: at(NUM), layerWhole: at(1), layerZ: at(NUM), meta: at(256),
    total,
  };
})();

const speedBucket = (t: number) => (t < 8 ? 0 : t - 7);
const learn = (cost: Int32Array, at: number, miss: number) => { cost[at] += ((bitLength(miss) << 7) - cost[at]) >> 2; };
const best = (cost: Int32Array, at: number, n: number) => {
  let b = 0, least = cost[at];
  for (let k = 1; k < n; ++k) {
    const v = cost[at + k];
    if (v < least) { least = v; b = k; }
  }
  return b;
};
const levelOf = (cost: number) => (cost >> 7 < 15 ? cost >> 7 : 15);

export const isLead = (blocks: number) => (blocks & LEAD) !== 0;
export const isFresh = (blocks: number) => (blocks & FRESH) !== 0;

export class PackedMovesV2 extends PackedBase {
  private model: Uint8Array;
  private learned: Uint8Array | null = null;
  private probs: Uint16Array;
  private reach: Float64Array;
  private caps: Float64Array;
  private roleCap: Float64Array;
  private flow: Float64Array;
  private area: Float64Array;
  private xyCost: Int32Array;
  private minorCost: Int32Array;
  private zCost: Int32Array;
  private valCost: Int32Array;
  private deCost: Int32Array;
  private twinCost: Int32Array;
  private clearCost: Int32Array;
  private last: Int32Array;
  private lastTime: Int32Array;
  private recentFlags: Recent;
  private recentValue: Recent[];
  private recentRetract: Recent;
  private recentFlow: Recent;

  private count = 0;
  private hi = new Int32Array(HISTORY * 16);
  private hu = new Uint32Array(this.hi.buffer);
  private hf = new Float32Array(this.hi.buffer);
  private sequences = new Int32Array(1 << 18);
  private corners = new Int32Array(1 << 17);
  private cornersRole = new Int32Array(1 << 17);
  private seqFuzzy = new Int32Array(1 << 17);
  private twinState = new Uint32Array(KEYS);
  private keyed = Array.from({ length: 4 }, () => new Uint32Array(KEYS));
  private recentState = new Recent();
  private match = -1;
  private matched = 0;
  private trail = 0;
  private shadow = -1;
  private shadowMiss = 0;
  private known = 0;
  private prLine = 0;
  private prFlags = 0;
  private prLayer = 0;
  private prState = 0;
  private prFeed = 0;
  private prWidth = 0;
  private prHeight = 0;
  private prMm3 = 0;
  private prX = 0;
  private prY = 0;
  private prZ = 0;
  private prDe = 0;
  private beforeFlags = 0;
  private bead = 0;
  private beadWidth = 0;
  private beadHeight = 0;
  private d = new Int32Array(12);
  private lastZ = 0;
  private slopeX = 0;
  private slopeY = 0;
  private guess = new Int32Array(26);
  private side = new Int32Array(7);
  private lift = new Int32Array(7);
  private sDx = 0;
  private sDy = 0;
  private sDz = 0;
  private sNear = -1;
  private rNear = new Int32Array(MAX_ROWS);
  private clearIn = NONE;
  private lastClearIn = 0;
  private clearEnd = NONE;
  private lastClearEnd = 0;
  private priorClearEnd = 0;

  constructor(h: Header, defs?: Uint32Array) {
    super(h.mode ?? 0, h.stateCount);
    this.eased = (this.mode & SMOOTH) !== 0;
    this.smooth = (this.mode >>> 8) / 10000 || 0.5;
    const buffer = new ArrayBuffer(88 * 8 + 640 * 4 + 6 * 256 + C.total * 2);
    this.model = new Uint8Array(buffer);
    let used = 0;
    const take = (bytes: number) => (used += bytes) - bytes;
    const f64 = (n: number) => new Float64Array(buffer, take(n * 8), n);
    const i32 = (n: number) => new Int32Array(buffer, take(n * 4), n);
    const recent = () => new Recent(buffer, take(256));
    this.reach = f64(4); this.caps = f64(4); this.roleCap = f64(32); this.flow = f64(32); this.area = f64(16).fill(START_AREA);
    this.xyCost = i32(16 * 13); this.minorCost = i32(16 * 7); this.zCost = i32(32 * 7); this.valCost = i32(6); this.deCost = i32(64);
    this.twinCost = i32(2); this.clearCost = i32(4); this.last = i32(4); this.lastTime = i32(16);
    this.recentFlags = recent(); this.recentValue = [recent(), recent(), recent()]; this.recentRetract = recent(); this.recentFlow = recent();
    this.probs = new Uint16Array(buffer, take(C.total * 2), C.total).fill(4096 << 3);
    if (defs) {
      this.defs.set(defs);
      this.stateCount = h.stateCount;
      for (let id = 0; id < h.stateCount; ++id) this.putState(id);
    }
  }

  get stateTable() {
    return this.defs.slice(0, this.stateCount * 8);
  }

  private begin(seed: DataView) {
    if (!this.learned) {
      this.reach.set([this.jx, this.jz, this.je, this.zAccel]);
      this.learned = this.model.slice();
    }
    this.model.set(this.learned);
    [this.jx, this.jz, this.je, this.zAccel] = this.reach;
    this.sequences.fill(0); this.corners.fill(0); this.cornersRole.fill(0); this.seqFuzzy.fill(0);
    this.twinState.fill(0);
    for (const k of this.keyed) k.fill(0);
    this.recentState = new Recent();
    this.count = 0; this.match = -1; this.matched = 0; this.trail = 0; this.shadow = -1; this.shadowMiss = 0;
    this.d.fill(0);
    this.lastZ = this.slopeX = this.slopeY = this.bead = this.beadWidth = this.beadHeight = this.lastX = this.lastY = 0;
    const u = (k: number) => seed.getUint32(k * 4, true), i = (k: number) => seed.getInt32(k * 4, true);
    this.prLine = u(0); this.prFlags = this.beforeFlags = u(1); this.prLayer = u(2); this.prState = u(3);
    this.prFeed = u(4); this.prWidth = u(5); this.prHeight = u(6); this.prMm3 = u(7);
    this.prX = i(8); this.prY = i(9); this.prZ = i(10); this.prDe = i(11); this.v = i(12);
    this.known = this.prState + 1;
    this.clearIn = this.clearEnd = i(13);
    this.lastClearIn = this.lastClearEnd = this.priorClearEnd = this.clearEnd === NONE ? 0 : this.clearEnd;
  }

  protected bit(at: number): number {
    const probs = this.probs, s = probs[at];
    let p = s >>> 3, n = s & 7, width = this.rWidth, code = this.rCode, b = 0;
    const bound = Math.imul(width >>> 12, p >>> 1) >>> 0;
    if (n < 4) ++n;
    if (code < bound) {
      width = bound;
      p += (8191 - p) >> n;
    } else {
      code = (code - bound) >>> 0;
      width = (width - bound) >>> 0;
      p -= p >> n;
      b = 1;
    }
    probs[at] = (p << 3) | n;
    if (width < 0x1000000) {
      const buf = this.buf;
      let pos = this.pos;
      do {
        width = (width << 8) >>> 0;
        code = ((code << 8) | buf[pos++]) >>> 0;
      } while (width < 0x1000000);
      this.pos = pos;
    }
    this.rWidth = width;
    this.rCode = code;
    return b;
  }

  private walk(at: number, n: number): number {
    const probs = this.probs, buf = this.buf;
    let width = this.rWidth, code = this.rCode, pos = this.pos, node = 1;
    for (; n > 0; --n) {
      const k = at + node, s = probs[k], p = s >>> 3, r = (s & 7) < 4 ? (s & 7) + 1 : 4;
      const bound = Math.imul(width >>> 12, p >>> 1) >>> 0;
      node <<= 1;
      if (code < bound) {
        width = bound;
        probs[k] = ((p + ((8191 - p) >> r)) << 3) | r;
      } else {
        code = (code - bound) >>> 0;
        width = (width - bound) >>> 0;
        probs[k] = ((p - (p >> r)) << 3) | r;
        node |= 1;
      }
      while (width < 0x1000000) {
        width = (width << 8) >>> 0;
        code = ((code << 8) | buf[pos++]) >>> 0;
      }
    }
    this.rWidth = width;
    this.rCode = code;
    this.pos = pos;
    return node;
  }

  protected tree(at: number, n: number): number {
    return this.walk(at, n) - (1 << n);
  }

  protected num(at: number): number {
    if (!this.bit(at)) return 0;
    let l: number;
    if (!this.bit(at + 1)) l = this.walk(at + 2, 2) - 4;
    else {
      l = this.walk(at + 6, 4) - 12;
      if (l === 19) l += this.raw(4);
    }
    if (!l) return this.bit(at + 22) ? -1 : 1;
    const down = this.bit(at + 23);
    let size: number;
    if (l > 20) size = 2 ** l + this.raw(l);
    else {
      const k = l < 2 ? 1 : 2, top = this.walk(at + 24 + (l - 1) * 3, k);
      size = l > k ? (top << (l - k)) + this.raw(l - k) : top;
    }
    return down ? -size : size;
  }

  readStates(body: Uint8Array, count: number) {
    if (count !== this.states.fan.length) throw new Error('invalid packed moves (states)');
    const c = C, defs = this.defs, follows = new Int32Array(1 << 16), recent = Array.from({ length: 8 }, () => new Recent());
    this.open(body);
    let at = 0;
    for (let id = 0; id < count; ++id) {
      const o = id * 8, was = id ? o - 8 : count * 8, next = follows[at], like = next ? next * 8 : was;
      let hits = next ? 3 : 1, h = 0;
      follows[at] = id;
      for (let k = 0; k < 8; ++k) {
        const old = defs[was + k];
        let v = k === 5 ? old : defs[like + k];
        if (!this.bit(c.defSame + k * 8 + hits)) hits |= 4;
        else {
          hits &= ~6;
          if (v !== old && !this.bit(c.defFollow + k)) v = old;
          else {
            const j = this.tree(c.defRecent + k * 64, 6);
            if (j < 63) v = recent[k].at(j);
            else {
              if (k > 5) v = (old + this.num(c.defNum + k * NUM)) >>> 0;
              else v = this.bit(c.defWhole + k) ? toBits((whole(toFloat(old), 1000, 1) + this.num(c.defNum + k * NUM)) / 1000) : this.raw(32);
              recent[k].add(v);
            }
          }
        }
        defs[o + k] = v;
        if (k !== 5 && k !== 7) h = Math.imul((h >>> 15) ^ h ^ v, 0x9e3779b1);
      }
      at = h >>> 16;
      this.putState(id);
    }
    this.close();
    this.stateCount = count;
  }

  private geometry(rows: number) {
    const c = C, { d, hi, hu, hf, sequences, seqFuzzy, deCost, flow, area } = this;
    const { rLine, rFlags, rLayer, rState, rFeed, rWidthA, rHeight, rMm3, rX, rY, rZ, rDe, rTwin, rNear } = this;
    let prFlags = this.prFlags, prX = this.prX, prY = this.prY, prZ = this.prZ, prDe = this.prDe;
    let prLine = this.prLine, prLayer = this.prLayer, prState = this.prState;
    let prFeed = this.prFeed, prWidth = this.prWidth, prHeight = this.prHeight, prMm3 = this.prMm3;
    let beforeFlags = this.beforeFlags;
    let match = this.match, matched = this.matched, trail = this.trail, count = this.count;
    let d0x = d[0], d0y = d[1], d0z = d[2], d1x = d[3], d1y = d[4], d1z = d[5];
    let d2x = d[6], d2y = d[7], d2z = d[8], d3x = d[9], d3y = d[10], d3z = d[11];
    let lastBead = this.bead, beadWidth = this.beadWidth, beadHeight = this.beadHeight;
    for (let idx = 0; idx < rows; ++idx) {
      const pt = prFlags & 15, bt = beforeFlags & 15;
      let same = 0, q = 0, o = 0, dx = 0, dy = 0, dz = 0;
      if (match >= 0) {
        q = (match << 4) & RING;
        o = ((match - 1) << 4) & RING;
        dx = hi[q] - hi[o];
        dy = hi[q + 1] - hi[o + 1];
        dz = hi[q + 2] - hi[o + 2];
        const ml = bitLength(matched);
        same = this.bit(c.match + trail * 8 + (ml < 7 ? ml : 7));
        trail = ((trail << 1) | same) & 7;
        if (same) {
          ++matched;
          this.shadow = match;
          this.shadowMiss = 0;
        } else {
          matched = 0;
          if (!trail) match = -1;
        }
      }
      let kind = hu[q + 4] & 0xffff;
      if (!same) {
        if (this.bit(c.flags + 256 * 64 + pt * 16 + bt)) {
          const k = this.tree(c.flags + (pt * 16 + bt) * 64, 6);
          kind = k < 63 ? this.recentFlags.at(k) : this.recentFlags.add(this.raw(16));
        } else kind = prFlags & 0xffff;
      }
      const t = kind & 15;
      const flags = ((this.bit(c.tool + t) ? this.raw(16) << 16 : prFlags & 0xffff0000) | kind) >>> 0;
      const twin = same ? q : -1;
      let nearIdx = -1;
      if (!same) {
        this.shape(t, flags, prX, prY, dx, dy, d0x, d0y, d0z, d1x, d1y, d3x, d3y, count);
        dx = this.sDx; dy = this.sDy; dz = this.sDz; nearIdx = this.sNear;
      }
      const x = prX + dx, y = prY + dy, z = prZ + dz;
      if (dz) this.lastZ = dz;
      const changed = flags !== prFlags ? 1 : 0;
      const layer = prLayer + this.num(c.layer + changed * NUM);
      const key = (flags & 15) | (((flags >>> 8) & 31) << 4) | (((flags >>> 16) & 7) << 9);
      const state = this.state(prState, key, t, changed, same, q, o);
      const at = (t * 2 + changed) * 8;
      const no = nearIdx >= 0 ? (nearIdx - 16) & RING : 0;
      const role = (flags >>> 8) & 31;
      const width = this.value(0, prWidth, same ? hu[q + 5] : 0, same ? hu[o + 5] : 0, nearIdx >= 0 ? hu[nearIdx + 5] : 0, nearIdx >= 0 ? hu[no + 5] : 0, key, at, changed, same, 0, role);
      const height = this.value(1, prHeight, same ? hu[q + 6] : 0, same ? hu[o + 6] : 0, nearIdx >= 0 ? hu[nearIdx + 6] : 0, nearIdx >= 0 ? hu[no + 6] : 0, key, at, changed, same, 0, role);
      let bead = lastBead;
      if (width !== beadWidth || height !== beadHeight) {
        const high = toFloat(height);
        bead = high * (toFloat(width) - high * BEAD_CORNER);
        lastBead = bead; beadWidth = width; beadHeight = height;
      }
      const feed = this.value(2, prFeed, same ? hu[q + 7] : 0, same ? hu[o + 7] : 0, nearIdx >= 0 ? hu[nearIdx + 7] : 0, nearIdx >= 0 ? hu[no + 7] : 0, key, at, changed, same, t === 10 && bead > 0 ? bead : 0, role);
      const diff = (width !== prWidth ? 1 : 0) | (height !== prHeight ? 2 : 0) | (feed !== prFeed ? 4 : 0) | (state !== prState ? 8 : 0);
      const line = prLine + (same ? hu[q + 8] - hu[o + 8] : 1) + this.num(c.line + (speedBucket(t) * 64 + diff * 4 + changed * 2 + same) * NUM);
      let l = 0;
      if (t === 10 || t === 9) l = length(dx, dy, dz) / 1000;
      const ext = (flags >>> 16) & 15;
      const slot = (count << 4) & RING;
      let de = 0, mm3Bits = 0;
      if (t === 10 && l > 0) {
        const effBead = bead <= 0 ? 1 : bead;
        if (same) {
          de = hi[q + 3] + this.num(c.deMatch + 16 * NUM);
        } else {
          const p0 = extrusion(((flow[role] * effBead * l) / area[ext]) * 1e5);
          const p1 = nearIdx >= 0 && hf[nearIdx + 11] > 0 ? extrusion(((hf[nearIdx + 11] * effBead * l) / area[ext]) * 1e5) : p0;
          const at = role * 2, bl = bitLength(round(l * 1000)) >> 1;
          de = (deCost[at + 1] < deCost[at] ? p1 : p0) + this.num(c.de + (changed * 8 + (bl < 7 ? bl : 7)) * NUM);
          learn(deCost, at, Math.abs(de - p0));
          learn(deCost, at + 1, Math.abs(de - p1));
        }
        const by = Math.fround((area[ext] * de) / 1e5 / l);
        const kept = toFloat(same ? hu[q + 9] : prMm3);
        const agree = Math.abs(by - kept) <= 2e-4 * Math.max(by, kept);
        const at = c.flow + ((same ? 4 + (de !== hi[q + 3] ? 2 : 0) : de < 500 ? 2 : 0) + (agree ? 1 : 0)) * 4;
        let mm3 = same ? kept : by;
        if (this.bit(at)) {
          if (!agree && !this.bit(at + 1)) mm3 = same ? by : kept;
          else {
            mm3 = this.bit(at + 2) ? Math.fround(by * (1 + this.num(c.flowSkew) / 10000)) : toFloat(this.raw(32));
            if (de > 100000 || (de > 2000 && Math.abs(by - mm3) > 0.1 * mm3)) area[ext] = (mm3 * l) / (de / 1e5);
          }
        }
        mm3Bits = toBits(mm3);
        const fl = mm3 / effBead;
        flow[role] = fl;
        hf[slot + 11] = fl;
      } else {
        hf[slot + 11] = 0;
        if (same) de = hi[q + 3] + this.num(c.deMatch + t * NUM);
        else if (t === 9 && l > 0) {
          let guess = 0;
          const p = length(d0x, d0y, 0);
          if (p > 0 && pt === 9) guess = extrusion((prDe * l * 1000) / p);
          de = guess + this.num(c.wipe + (pt === 9 ? NUM : 0));
        } else {
          const k = this.tree(c.retract + (t * 16 + pt) * 64, 6);
          de = k < 63 ? this.recentRetract.at(k) | 0 : this.recentRetract.add(this.num(c.retractNum + t * NUM)) | 0;
        }
        mm3Bits = prMm3;
        if (this.bit(c.flowKept + t)) {
          const k = this.tree(c.flowRecent, 6);
          mm3Bits = k < 63 ? this.recentFlow.at(k) : this.recentFlow.add(this.raw(32));
        }
      }
      rLine[idx] = line; rFlags[idx] = flags; rLayer[idx] = layer; rState[idx] = state;
      rFeed[idx] = feed; rWidthA[idx] = width; rHeight[idx] = height; rMm3[idx] = mm3Bits;
      rX[idx] = x; rY[idx] = y; rZ[idx] = z; rDe[idx] = de; rTwin[idx] = twin; rNear[idx] = nearIdx;
      hi[slot] = x; hi[slot + 1] = y; hi[slot + 2] = z; hi[slot + 3] = de;
      hu[slot + 4] = flags; hu[slot + 8] = line; hu[slot + 9] = mm3Bits; hi[slot + 10] = state;
      hu[slot + 5] = width; hu[slot + 6] = height; hu[slot + 7] = feed;
      d3x = d2x; d3y = d2y; d3z = d2z;
      d2x = d1x; d2y = d1y; d2z = d1z;
      d1x = d0x; d1y = d0y; d1z = d0z;
      d0x = dx; d0y = dy; d0z = dz;
      ++count;
      if (match >= 0) ++match;
      if (this.shadow >= 0) ++this.shadow;
      if (count >= 4) {
        let h = Math.imul(d2x, 0x9e3779b1);
        h = Math.imul((h >>> 15) ^ h ^ d2y, 0x85ebca77);
        h = Math.imul(h ^ d1x, 0x9e3779b1);
        h = Math.imul((h >>> 15) ^ h ^ d1y, 0x85ebca77);
        h = Math.imul(h ^ dx, 0x9e3779b1);
        h = Math.imul((h >>> 15) ^ h ^ dy, 0x85ebca77) >>> 14;
        if (match < 0 || !matched) {
          const rawJ = sequences[h];
          const j = rawJ > 0 && rawJ < count && rawJ > count - HISTORY + 2 ? rawJ : 0;
          if (j > 0 && j !== match) {
            match = j;
            matched = 0;
            trail = 7;
          }
        }
        sequences[h] = count;
        if (twin < 0) {
          let fuzzy = Math.imul(d2x >> 7, 0x9e3779b1);
          fuzzy = Math.imul((fuzzy >>> 15) ^ fuzzy ^ (d2y >> 7), 0x85ebca77);
          fuzzy = Math.imul(fuzzy ^ (d1x >> 7), 0x9e3779b1);
          fuzzy = Math.imul((fuzzy >>> 15) ^ fuzzy ^ (d1y >> 7), 0x85ebca77);
          fuzzy = Math.imul(fuzzy ^ (dx >> 7), 0x9e3779b1);
          fuzzy = Math.imul((fuzzy >>> 15) ^ fuzzy ^ (dy >> 7), 0x85ebca77) >>> 15;
          if (this.shadow < 0) {
            const rawS = seqFuzzy[fuzzy];
            const j = rawS > 0 && rawS < count && rawS > count - HISTORY + 2 ? rawS : 0;
            if (j > 0) {
              this.shadow = j;
              this.shadowMiss = 0;
            }
          }
          seqFuzzy[fuzzy] = count;
        }
      }
      beforeFlags = prFlags;
      prLine = line; prFlags = flags; prLayer = layer; prState = state;
      prFeed = feed; prWidth = width; prHeight = height; prMm3 = mm3Bits;
      prX = x; prY = y; prZ = z; prDe = de;
    }
    d[0] = d0x; d[1] = d0y; d[2] = d0z; d[3] = d1x; d[4] = d1y; d[5] = d1z;
    d[6] = d2x; d[7] = d2y; d[8] = d2z; d[9] = d3x; d[10] = d3y; d[11] = d3z;
    this.prLine = prLine; this.prFlags = prFlags; this.prLayer = prLayer; this.prState = prState;
    this.prFeed = prFeed; this.prWidth = prWidth; this.prHeight = prHeight; this.prMm3 = prMm3;
    this.prX = prX; this.prY = prY; this.prZ = prZ; this.prDe = prDe;
    this.beforeFlags = beforeFlags;
    this.match = match; this.matched = matched; this.trail = trail; this.count = count;
    this.bead = lastBead; this.beadWidth = beadWidth; this.beadHeight = beadHeight;
  }

  private shape(
    t: number, flags: number, prX: number, prY: number, mx: number, my: number,
    d0x: number, d0y: number, d0z: number, d1x: number, d1y: number, d3x: number, d3y: number, count: number,
  ) {
    const c = C, { hi, corners, cornersRole, guess: g, side, lift, xyCost, minorCost, zCost } = this;
    const cell = cellOf(prX >> 8, prY >> 8) >>> 1;
    const roleCell = (cell ^ (Math.imul(flags & 0x1f0f, 0x9e3779b1) >>> 15)) & 0x1ffff;
    g[8] = g[9] = g[10] = g[11] = g[16] = g[17] = g[18] = g[19] = g[20] = g[21] = g[22] = g[23] = g[24] = g[25] = 0;
    let nx = 0, ny = 0, shdx = 0, shdy = 0, shdZ = 0, nearIdx = -1, shdRow = -1;
    g[2] = d0x; g[3] = d0y;
    g[4] = -d1x; g[5] = -d1y;
    g[6] = d1x; g[7] = d1y;
    const K = 1 / 1024;
    const ax = d0x * K, ay = d0y * K, bx = d1x * K, by = d1y * K;
    const la = d0x || d0y ? Math.sqrt(ax * ax + ay * ay) : 0;
    const lb = d1x || d1y ? Math.sqrt(bx * bx + by * by) : 0;
    if (la > 0 && lb > 0) {
      const inv = 1 / (la * lb);
      const rx = (ax * bx + ay * by) * inv, ry = (ay * bx - ax * by) * inv;
      g[8] = round(d0x * rx - d0y * ry);
      g[9] = round(d0x * ry + d0y * rx);
    }
    const rawNear = corners[cell];
    const near = rawNear > 0 && rawNear < count && rawNear > count - HISTORY + 2 ? rawNear : 0;
    if (near > 0) {
      const jm = (near << 4) & RING, im = ((near - 1) << 4) & RING;
      nearIdx = jm;
      g[10] = hi[jm] - prX;
      g[11] = hi[jm + 1] - prY;
      nx = hi[jm] - hi[im];
      ny = hi[jm + 1] - hi[im + 1];
      g[18] = nx;
      g[19] = ny;
    }
    g[12] = d3x; g[13] = d3y;
    g[14] = mx; g[15] = my;
    const rawRN = cornersRole[roleCell];
    const rnear = rawRN > 0 && rawRN < count && rawRN > count - HISTORY + 2 ? rawRN : 0;
    if (rnear > 0) {
      const jm = (rnear << 4) & RING, im = ((rnear - 1) << 4) & RING;
      g[16] = hi[jm] - prX;
      g[17] = hi[jm + 1] - prY;
      g[20] = hi[jm] - hi[im];
      g[21] = hi[jm + 1] - hi[im + 1];
      if (nearIdx < 0) nearIdx = jm;
    }
    let shadow = this.shadow, shadowMiss = this.shadowMiss;
    const sj = shadow > 0 && shadow < count && shadow > count - HISTORY + 2 ? shadow : 0;
    if (sj > 0) {
      const sm = (sj << 4) & RING, sp = ((sj - 1) << 4) & RING;
      shdRow = sm;
      shdx = hi[sm] - hi[sp];
      shdy = hi[sm + 1] - hi[sp + 1];
      shdZ = hi[sm + 2] - hi[sp + 2];
      g[22] = shdx;
      g[23] = shdy;
      g[24] = hi[sm] - prX;
      g[25] = hi[sm + 1] - prY;
    }
    const xyBase = t * 13;
    const sel = best(xyCost, xyBase, 13), xyLevel = levelOf(xyCost[xyBase + sel]);
    let agx = g[sel * 2], agy = g[sel * 2 + 1];
    if (!agx && !agy) { agx = d0x; agy = d0y; }
    const a = Math.abs(agy) > Math.abs(agx) ? 1 : 0, b = 1 - a;
    const miss = this.num(c.major + (sel * 16 + xyLevel) * NUM);
    const da = g[sel * 2 + a] + miss;
    side[0] = g[sel * 2 + b];
    side[1] = side[2] = side[3] = side[4] = side[5] = side[6] = 0;
    if (da) {
      const fda = da * K;
      let wa = a ? d0y : d0x, wb = a ? d0x : d0y;
      if (wa && wb) { const v = round((fda * wb) / (wa * K)); if (Math.abs(v) < 2097152) side[1] = v; }
      wa = a ? d1y : d1x; wb = a ? d1x : d1y;
      if (wa && wb) { const v = round((fda * wb) / (wa * K)); if (Math.abs(v) < 2097152) side[2] = v; }
      wa = a ? d3y : d3x; wb = a ? d3x : d3y;
      if (wa && wb) { const v = round((fda * wb) / (wa * K)); if (Math.abs(v) < 2097152) side[3] = v; }
      wa = a ? ny : nx; wb = a ? nx : ny;
      if (wa && wb) { const v = round((fda * wb) / (wa * K)); if (Math.abs(v) < 2097152) side[4] = v; }
      wa = a ? g[9] : g[8]; wb = a ? g[8] : g[9];
      if (wa && wb) { const v = round((fda * wb) / (wa * K)); if (Math.abs(v) < 2097152) side[5] = v; }
      wa = a ? shdy : shdx; wb = a ? shdx : shdy;
      if (wa && wb) { const v = round((fda * wb) / (wa * K)); if (Math.abs(v) < 2097152) side[6] = v; }
    }
    const minBase = t * 7;
    const s = best(minorCost, minBase, 7), minLevel = levelOf(minorCost[minBase + s]);
    const mb = Math.min(bitLength(Math.abs(miss)) >> 1, 3);
    const db = side[s] + this.num(c.minor + ((s * 16 + minLevel) * 4 + mb) * NUM);
    for (let k = 0; k < 7; ++k) learn(minorCost, minBase + k, Math.abs(db - side[k]));
    const dx = a ? db : da;
    const dy = a ? da : db;
    for (let k = 0; k < 13; ++k) learn(xyCost, xyBase + k, Math.abs(dx - g[k * 2]) + Math.abs(dy - g[k * 2 + 1]));
    if (shadow >= 0) {
      const err0 = Math.abs(dx - shdx) + Math.abs(dy - shdy);
      if (err0 > 200) {
        let bestOff = 0, bestErr = err0;
        for (let oi = 0; oi < 4; ++oi) {
          const off = oi === 0 ? 1 : oi === 1 ? -1 : oi === 2 ? 2 : -2;
          const cand = shadow + off;
          if (cand > 0 && cand < count && cand > count - HISTORY + 2) {
            const sm2 = (cand << 4) & RING, sp2 = ((cand - 1) << 4) & RING;
            const e = Math.abs(dx - (hi[sm2] - hi[sp2])) + Math.abs(dy - (hi[sm2 + 1] - hi[sp2 + 1]));
            if (e < bestErr) { bestErr = e; bestOff = off; }
          }
        }
        if (bestOff !== 0 && bestErr <= 150) {
          shadow += bestOff;
          shdRow = (shadow << 4) & RING;
          shadowMiss = 0;
        } else {
          ++shadowMiss;
          if (shadowMiss >= 3) shadow = -1;
        }
      } else {
        shadowMiss = 0;
      }
    }
    if (shadow < 0) {
      if (rnear > 0) {
        const jm = (rnear << 4) & RING, im = ((rnear - 1) << 4) & RING;
        if (Math.abs(dx - (hi[jm] - hi[im])) + Math.abs(dy - (hi[jm + 1] - hi[im + 1])) <= 200) {
          shadow = rnear; shadowMiss = 0; shdRow = jm;
        }
      } else if (near > 0) {
        const jm = (near << 4) & RING, im = ((near - 1) << 4) & RING;
        if (Math.abs(dx - (hi[jm] - hi[im])) + Math.abs(dy - (hi[jm + 1] - hi[im + 1])) <= 200) {
          shadow = near; shadowMiss = 0; shdRow = jm;
        }
      }
    }
    this.shadow = shadow;
    this.shadowMiss = shadowMiss;
    const still = !dx && !dy ? 1 : 0;
    const lastZ = this.lastZ;
    lift[1] = -lastZ;
    lift[2] = lastZ;
    lift[3] = lift[4] = lift[5] = 0;
    lift[6] = shdZ;
    if (d0z && la > 0) {
      const fdx = dx * K, fdy = dy * K;
      const v = round((d0z * Math.sqrt(fdx * fdx + fdy * fdy)) / la);
      if (Math.abs(v) < 2097152) lift[3] = v;
    }
    if (nearIdx >= 0) {
      const v = hi[nearIdx + 2] - hi[((nearIdx - 16) & RING) + 2];
      if (Math.abs(v) < 2097152) lift[4] = v;
    }
    const slopeX = this.slopeX, slopeY = this.slopeY;
    if (slopeX || slopeY) {
      const v = round(slopeX * dx + slopeY * dy);
      if (Math.abs(v) < 2097152) lift[5] = v;
    }
    const zBase = (t * 2 + still) * 7;
    const u = best(zCost, zBase, 7), zLevel = levelOf(zCost[zBase + u]);
    const dz = lift[u] + this.num(c.z + ((u * 16 + zLevel) * 2 + still) * NUM);
    for (let k = 0; k < 7; ++k) learn(zCost, zBase + k, Math.abs(dz - lift[k]));
    if ((dz || d0z) && (dx || dy)) {
      const fdx = dx * K, fdy = dy * K;
      const det = fdx * ay - fdy * ax;
      if (Math.abs(det) > 1e4 * (K * K)) {
        const ngx = ((dz * K) * ay - (d0z * K) * fdy) / det;
        const ngy = (fdx * (d0z * K) - ax * (dz * K)) / det;
        if (Math.abs(ngx) < 10 && Math.abs(ngy) < 10) {
          this.slopeX = slopeX * 0.5 + ngx * 0.5;
          this.slopeY = slopeY * 0.5 + ngy * 0.5;
        }
      }
    }
    corners[cell] = count;
    cornersRole[roleCell] = count;
    this.sDx = dx; this.sDy = dy; this.sDz = dz;
    this.sNear = shdRow >= 0 ? shdRow : nearIdx;
  }

  private state(was: number, key: number, t: number, changed: number, same: number, q: number, o: number): number {
    const c = C, hi = this.hi, keyed = this.keyed[3], twinState = this.twinState;
    key = cellOf(was, key) >>> 2;
    const qs = same ? hi[q + 10] : 0, qo = same ? hi[o + 10] : 0, moved = qs !== qo ? 1 : 0;
    let st = was;
    if (this.bit(c.stateSame + ((changed * 2 + same) * 2 + moved) * 16 + t)) {
      st = moved ? this.twinned(was, changed, qs, qo) : -1;
      if (st < 0) {
        const k = keyed[key];
        if (k > 0 && k - 1 !== was && !this.bit(c.stateKey + changed)) st = k - 1;
        else if (this.bit(c.stateNew + changed)) {
          const i = this.tree(c.stateRecent, 6);
          if (i < 63) st = this.recentState.at(i);
          else {
            st = this.recentState.add(this.known + this.num(c.stateFar));
            if (st >= this.known) this.known = st + 1;
          }
        } else st = this.recentState.add(this.known++);
      }
      if (st >= this.stateCount) throw new Error('invalid packed moves (state)');
    }
    keyed[key] = st + 1;
    if (same) twinState[qs & 0xffff] = st + 1;
    return st;
  }

  private twinned(was: number, changed: number, qs: number, qo: number): number {
    const c = C, seen = this.twinState[qs & 0xffff] - 1, next = was + qs - qo;
    let tried = was;
    if (seen >= 0 && seen !== was) {
      if (!this.bit(c.stateTwin + changed)) return seen;
      tried = seen;
    }
    if (next >= 0 && next < this.known && next !== was && next !== tried) {
      if (!this.bit(c.stateTwin + 2 + changed)) return next;
      tried = next;
    }
    return qs !== was && qs !== tried && !this.bit(c.stateTwin + 4 + changed) ? qs : -1;
  }

  private value(k: number, was: number, qv: number, ov: number, nv: number, nov: number, key: number, at: number, changed: number, same: number, bead: number, role: number): number {
    const c = C, keyed = this.keyed[k];
    const g = keyed[key];
    let v = was, how = 0;
    if (same && qv !== ov) {
      v = qv;
      how = 1;
    } else if (!same && k < 2 && nv && nv !== nov && nv !== was) {
      v = nv;
      how = 3;
    } else if (changed && g) {
      v = g;
      how = 2;
    }
    if (this.bit(c.valueSame + k * 256 + at + how * 2 + same)) {
      if (!same && nv && nv !== v && !this.bit(c.valueNear + k * 2 + changed)) {
        v = nv;
      } else if (this.bit(c.valueOld + k * 2 + changed)) {
        const i = this.tree(c.valueRecent + (k * 2 + changed) * 64, 6);
        v = this.recentValue[k].at(i);
      } else {
        v = this.fresh(k, was, nv, bead, role);
        this.recentValue[k].add(v);
      }
    }
    keyed[key] = v;
    return v;
  }

  private fresh(k: number, was: number, nv: number, bead: number, role: number): number {
    const c = C;
    if (!this.bit(c.valueWhole + k)) return this.raw(32);
    if (k < 2) {
      const scale = k ? 2000 : 1000, last = this.last, cost = this.valCost, at = k * 3;
      const a = whole(toFloat(was), scale, 1), b = 2 * last[k] - last[k + 2], d = nv ? whole(toFloat(nv), scale, 1) : a;
      const sel = best(cost, at, 3);
      const n = (sel === 0 ? a : sel === 1 ? b : d) + this.num(c.valueNum + k * NUM);
      learn(cost, at, Math.abs(n - a));
      learn(cost, at + 1, Math.abs(n - b));
      learn(cost, at + 2, Math.abs(n - d));
      last[k + 2] = last[k];
      last[k] = n;
      return toBits(n / scale);
    }
    const { caps, roleCap } = this;
    if (bead) {
      if (!this.bit(c.capped)) {
        const n = round(roleCap[role] / bead) + this.num(c.capNum);
        roleCap[role] = n * bead;
        return toBits(n / 100);
      }
      let hit = 0;
      while (hit < 4 && this.bit(c.capped + 1 + hit)) ++hit;
      if (hit < 4) {
        const limit = caps[hit], n = round(limit / bead) + this.num(c.capNum);
        caps.copyWithin(1, 0, hit);
        caps[0] = roleCap[role] = limit;
        return toBits(n / 100);
      }
    }
    const n = whole(toFloat(was), 100, 1) + this.num(c.valueNum + 2 * NUM);
    if (bead) {
      caps.copyWithin(1, 0, 3);
      caps[0] = roleCap[role] = n * bead;
    }
    return toBits(n / 100);
  }

  private emit(out: MoveChunk, outOff: number, n: number, count: number, fx: number, fy: number, fz: number, fde: number, fFlags: number, fWidth: number, fHeight: number, extended: boolean) {
    const c = C, { rLine, rFlags, rLayer, rState, rFeed, rWidthA, rHeight, rMm3, rX, rY, rZ, rDe, rTwin, rNear, pSpeed, pAccel, pLength, limits, hi, lastTime, clearCost, twinCost } = this;
    const base = this.count - n;
    const oPos = out.pos, oType = out.type, oRole = out.role, oExt = out.extruder, oCp = out.cp;
    const oDe = out.de, oFeed = out.feed, oWidth = out.width, oHeight = out.height, oMm3 = out.mm3;
    const oTime = out.time, oState = out.state, oGcode = out.gcode, oLayer = out.layer;
    const oActual = out.actual, oClear = out.clearance;
    const end = outOff + count;
    let missed = 0, o = outOff;
    let v = this.v, clearIn = this.clearIn, lastClearIn = this.lastClearIn;
    let clearEnd = this.clearEnd, lastClearEnd = this.lastClearEnd, priorClearEnd = this.priorClearEnd;
    let cFeedB = 0, cFeed = 0, cWB = 0, cW = 0, cHB = 0, cH = 0, cMB = 0, cM = 0;
    for (let i = 0; i < n; ++i) {
      const flags = rFlags[i], t = flags & 15, len = pLength[i], twin = rTwin[i], near = rNear[i];
      let top = 0, dt = 0, cruise = 0;
      this.stops = 0;
      if (len > 0) {
        const accel = pAccel[i], speed = pSpeed[i];
        const v0 = v / 100, reach = 2 * accel * len;
        const v0sq = v0 * v0;
        const low = v0sq > reach ? Math.sqrt(v0sq - reach) : 0, high = Math.sqrt(v0sq + reach);
        const nt = i + 1 < n ? rFlags[i + 1] & 15 : 0;
        const plan = round(Math.max(low, Math.min(high, limits[i], speed)) * 100);
        const told = twin < 0 ? 0 : hi[twin + 12];
        const apart = twin >= 0 && Math.abs(told - plan) > 1 + Math.floor(plan / 2000);
        const how = twin < 0 ? 0 : !apart ? 1 : twinCost[1] < twinCost[0] ? 3 : 2;
        const off = this.num(c.speed + (((speedBucket(t) * 4 + speedBucket(nt)) * 2 + missed) * 4 + how) * NUM);
        missed = off ? 1 : 0;
        v = (how === 3 ? told : plan) + off;
        if (apart) {
          learn(twinCost, 0, Math.abs(v - plan));
          learn(twinCost, 1, Math.abs(v - told));
        }
        const v1 = v / 100;
        top = this.top(i, v0, v1);
        this.motion(accel, len, v0, v1, top, t >= 8);
        const kept = twin >= 0 ? hi[twin + 15] : 0, twinKind = twin < 0 ? 0 : kept ? 2 : 1;
        if (this.bit(c.kind + twinKind * 16 + t)) {
          cruise = (kept || round(top * 100)) + this.num(c.cruise + (kept ? NUM : 0));
          top = cruise / 100;
          this.motion(accel, len, v0, v1, top, t >= 8);
          const inner = this.stops, pAt0 = this.at0, pAt1 = this.at1;
          dt = this.took;
          if (this.bit(c.placed + (kept ? 1 : 0))) {
            this.stops = inner + this.num(c.inner);
            if (this.stops < 0 || this.stops > 2) throw new Error('invalid packed moves (points)');
            for (let j = 0; j < this.stops; ++j) {
              const hasPred = j < inner;
              const pred = hasPred ? round((j ? pAt1 : pAt0) * 250) : 0;
              const at = (pred + this.num(c.place + (hasPred ? NUM : 0))) / 250;
              if (j) this.at1 = at;
              else this.at0 = at;
            }
          } else this.stops = inner;
          this.learnLift(i, v0, v1, top);
        } else dt = this.took;
      } else v += this.num(c.idle + t * NUM);
      const predTicks = len === 0 ? (twin >= 0 ? hi[twin + 14] : lastTime[t]) : twin >= 0 ? hi[twin + 14] : 0;
      const ticks = this.num(c.time + t * NUM);
      const actualTicks = predTicks + ticks;
      if (len === 0) lastTime[t] = actualTicks;
      dt += actualTicks / 1e4;
      const slot = ((base + i) << 4) & RING;
      hi[slot + 12] = v > 0 ? v : 0;
      hi[slot + 14] = actualTicks;
      hi[slot + 15] = cruise;
      const stops = this.stops;
      if (o + stops >= end) throw new Error('invalid packed moves (count)');
      const rx = rX[i], ry = rY[i], rz = rZ[i], rde = rDe[i];
      const fBits = rFeed[i], wBits = rWidthA[i], hBits = rHeight[i], mBits = rMm3[i];
      if (fBits !== cFeedB) { cFeedB = fBits; cFeed = toFloat(fBits); }
      if (wBits !== cWB) { cWB = wBits; cW = toFloat(wBits); }
      if (hBits !== cHB) { cHB = hBits; cH = toFloat(hBits); }
      if (mBits !== cMB) { cMB = mBits; cM = toFloat(mBits); }
      const feed = cFeed, width = cW, height = cH, mm3 = cM;
      const role = flags >>> 8, ext = flags >>> 16, cp = flags >>> 24;
      const st = rState[i], line = rLine[i], layer = rLayer[i];
      if (stops > 0) {
        const lerp = (fFlags & 127) === (flags & 127);
        const fw = lerp ? toFloat(fWidth) : 0, fh = lerp ? toFloat(fHeight) : 0;
        for (let j = 0; j < stops; ++j, ++o) {
          const o3 = o * 3;
          const s = (j ? this.at1 : this.at0) / len;
          oPos[o3] = (fx + s * (rx - fx)) / 1000;
          oPos[o3 + 1] = (fy + s * (ry - fy)) / 1000;
          oPos[o3 + 2] = (fz + s * (rz - fz)) / 1000;
          oType[o] = flags | 0x80;
          oRole[o] = role; oExt[o] = ext; oCp[o] = cp;
          if (lerp) {
            oDe[o] = (fde + s * (rde - fde)) / 1e5;
            oWidth[o] = fw * (1 - s) + width * s;
            oHeight[o] = fh * (1 - s) + height * s;
          } else {
            oDe[o] = rde / 1e5; oWidth[o] = width; oHeight[o] = height;
          }
          oFeed[o] = feed; oMm3[o] = mm3; oTime[o] = 0;
          oState[o] = st; oGcode[o] = line; oLayer[o] = layer;
          if (this.bit(c.clearInSame + (clearIn === NONE ? 16 : 0) + t)) {
            const none = clearIn === NONE;
            if (!none && this.bit(c.clearInNone)) clearIn = NONE;
            else lastClearIn = clearIn = lastClearIn + this.num(c.clearInNum + (none ? NUM : 0));
          }
          if (extended) {
            oActual[o] = top;
            oClear[o] = clearIn === NONE ? NaN : clearIn / 100;
          }
        }
      }
      const o3 = o * 3;
      oPos[o3] = rx / 1000; oPos[o3 + 1] = ry / 1000; oPos[o3 + 2] = rz / 1000;
      oType[o] = flags; oRole[o] = role; oExt[o] = ext; oCp[o] = cp;
      oDe[o] = rde / 1e5; oFeed[o] = feed; oWidth[o] = width; oHeight[o] = height; oMm3[o] = mm3;
      oTime[o] = dt; oState[o] = st; oGcode[o] = line; oLayer[o] = layer;
      let twinHit = false;
      if (twin >= 0) {
        const tv = hi[twin + 13];
        if (!this.bit(c.clearEndTwin + (tv === NONE ? 1 : 0))) {
          twinHit = true;
          clearEnd = tv;
          if (tv !== NONE) {
            priorClearEnd = lastClearEnd;
            lastClearEnd = tv;
          }
        }
      }
      if (!twinHit) {
        const c0 = lastClearEnd;
        const c1 = 2 * lastClearEnd - priorClearEnd;
        const c2 = near >= 0 && hi[near + 13] !== NONE ? hi[near + 13] : lastClearEnd;
        const c3 = twin >= 0 && hi[twin + 13] !== NONE ? hi[twin + 13] : lastClearEnd;
        if (this.bit(c.clearEndSame + (clearEnd === NONE ? 16 : 0) + t)) {
          const none = clearEnd === NONE;
          if (!none && this.bit(c.clearEndNone)) clearEnd = NONE;
          else {
            const sel = best(clearCost, 0, 4);
            const pred = sel === 0 ? c0 : sel === 1 ? c1 : sel === 2 ? c2 : c3;
            clearEnd = pred + this.num(c.clearEndNum + (sel * 2 + (none ? 1 : 0)) * NUM);
            learn(clearCost, 0, Math.abs(clearEnd - c0));
            learn(clearCost, 1, Math.abs(clearEnd - c1));
            learn(clearCost, 2, Math.abs(clearEnd - c2));
            learn(clearCost, 3, Math.abs(clearEnd - c3));
            priorClearEnd = lastClearEnd;
            lastClearEnd = clearEnd;
          }
        }
      }
      hi[slot + 13] = clearEnd;
      if (extended) {
        oActual[o] = v / 100;
        oClear[o] = clearEnd === NONE ? NaN : clearEnd / 100;
      }
      ++o;
      fx = rx; fy = ry; fz = rz; fde = rde; fFlags = flags; fWidth = wBits; fHeight = hBits;
    }
    this.v = v;
    this.clearIn = clearIn; this.lastClearIn = lastClearIn;
    this.clearEnd = clearEnd; this.lastClearEnd = lastClearEnd; this.priorClearEnd = priorClearEnd;
    if (o !== end) throw new Error('invalid packed moves (moves)');
  }

  block(body: Uint8Array, rows: number, out: MoveChunk, extended: boolean, outOff = 0, outCount = out.count) {
    if (rows > MAX_ROWS || rows > outCount) throw new Error('invalid packed moves (rows)');
    this.open(body);
    const fx = this.prX, fy = this.prY, fz = this.prZ, fde = this.prDe, fflags = this.prFlags, fwidth = this.prWidth, fheight = this.prHeight;
    this.geometry(rows);
    this.plan(rows, fx, fy, fz);
    this.emit(out, outOff, rows, outCount, fx, fy, fz, fde, fflags, fwidth, fheight, extended);
    this.close();
  }

  segment(body: Uint8Array, blocks: number, out: MoveChunk, extended: boolean) {
    const dv = new DataView(body.buffer, body.byteOffset, body.byteLength);
    let at = 0, done = 0;
    if (isFresh(blocks)) {
      this.begin(dv);
      at = SEED;
    }
    for (let left = blocks & ~(LEAD | FRESH); left > 0; --left) {
      const n = dv.getUint32(at, true), rows = dv.getUint32(at + 4, true), end = at + 12 + dv.getUint32(at + 8, true);
      if (done + n > out.count) throw new Error('invalid packed moves (segment)');
      this.block(body.subarray(at + 12, end), rows, out, extended, done, n);
      done += n;
      at = end;
    }
    if (done !== out.count) throw new Error('invalid packed moves (segment)');
  }

  tail(body: Uint8Array, layers: number, meta: number): { layers: LayerRec[]; meta: Uint8Array } {
    return this.readTail(C, body, layers, meta);
  }
}
