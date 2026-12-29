import { type Header, type LayerRec, type MoveChunk } from './format';
import { BEAD_CORNER, CORNER, HISTORY, KEYS, MASK, MAX_ROWS, NONE, PackedBase, Recent, START_AREA, bitLength, cellOf, extrusion, round, toBits, toFloat, whole } from './packed_base';

const NUM = 160, FEED_UNIT = 0.01666666753590107;

class Picks {
  private cost: Int32Array;
  private n: number;
  level = 0;
  constructor(sets: number, n: number) {
    this.cost = new Int32Array(sets * n);
    this.n = n;
  }
  best(set: number) {
    const cost = this.cost, n = this.n, at = set * n;
    let b = 0, bv = cost[at];
    for (let k = 1; k < n; ++k) {
      const cv = cost[at + k];
      if (cv < bv) { b = k; bv = cv; }
    }
    const lv = bv >> 7;
    this.level = lv < 15 ? lv : 15;
    return b;
  }
  learn(set: number, k: number, miss: number) {
    const cost = this.cost, at = set * this.n + k;
    cost[at] += (((32 - Math.clz32(miss)) << 7) - cost[at]) >> 2;
  }
  first(set: number, a: number, b: number) {
    const at = set * this.n;
    return this.cost[at + a] < this.cost[at + b];
  }
}

export class PackedMovesV1 extends PackedBase {
  private probs: Uint32Array;
  private c;
  private count = 0;
  private hx = new Int32Array(HISTORY);
  private hy = new Int32Array(HISTORY);
  private hz = new Int32Array(HISTORY);
  private hde = new Int32Array(HISTORY);
  private hflags = new Uint32Array(HISTORY);
  private hw = new Uint32Array(HISTORY);
  private hh = new Uint32Array(HISTORY);
  private hf = new Uint32Array(HISTORY);
  private hline = new Uint32Array(HISTORY);
  private hmm3 = new Uint32Array(HISTORY);
  private hv = new Uint32Array(HISTORY);
  private sequences = new Int32Array(1 << 18);
  private corners = new Int32Array(1 << 18);
  private match = -1;
  private matched = 0;
  private trail = 0;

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

  private d0 = 0; private d1 = 0; private d2 = 0;
  private d3 = 0; private d4 = 0;
  private d6 = 0; private d7 = 0;
  private d9 = 0; private d10 = 0;
  private lastZ = 0;
  private xyPick = new Picks(16, 9);
  private minorPick = new Picks(16, 5);
  private zPick = new Picks(32, 4);
  private twinPick = new Picks(1, 2);
  private guess = new Int32Array(18);
  private side = new Int32Array(5);
  private lift = new Int32Array(4);
  private recentFlags = new Recent();
  private recentState = new Recent();
  private recentDef = Array.from({ length: 8 }, () => new Recent());
  private recentV0 = new Recent();
  private recentV1 = new Recent();
  private recentV2 = new Recent();
  private recentRetract = new Recent();
  private recentFlow = new Recent();
  private keyed0 = new Uint32Array(KEYS);
  private keyed1 = new Uint32Array(KEYS);
  private keyed2 = new Uint32Array(KEYS);
  private keyed3 = new Uint32Array(KEYS);
  private cap0 = 0;
  private cap1 = 0;
  private flow = new Float64Array(32);
  private area = START_AREA;
  private clear = NONE;
  private lastClear = 0;

  constructor(h: Header) {
    super(h.mode ?? 0, h.stateCount);
    this.eased = (this.mode & CORNER) !== 0;
    let total = 0;
    const at = (length: number) => (total += length) - length;
    this.c = {
      match: at(64), flags: at(256 * 64), tool: at(16), major: at(9 * 16 * NUM), minor: at(5 * 32 * NUM), z: at(64 * NUM),
      layer: at(2 * NUM), line: at(16 * 64 * NUM), stateSame: at(64), stateKey: at(2), stateNew: at(2), stateRecent: at(64),
      defSame: at(8), defRecent: at(8 * 64), defWhole: at(8), defNum: at(8 * NUM),
      valueSame: at(3 * 256), valueRecent: at(3 * 2 * 64), valueWhole: at(3), valueNum: at(3 * NUM),
      capped: at(2), capNum: at(NUM), deMatch: at(17 * NUM), de: at(16 * NUM), wipe: at(2 * NUM),
      retract: at(256 * 64), retractNum: at(16 * NUM), flow: at(3), flowSkew: at(NUM), flowKept: at(16), flowRecent: at(64),
      speed: at(2048 * NUM), idle: at(16 * NUM), kind: at(16), cruise: at(NUM), placed: at(1), inner: at(NUM), place: at(NUM),
      time: at(16 * NUM), clearSame: at(64), clearNone: at(1), clearNum: at(2 * NUM),
      layerID: at(NUM), layerFirst: at(NUM), layerWhole: at(1), layerZ: at(NUM), meta: at(256),
    };
    this.probs = new Uint32Array(total).fill(32768 << 4);
  }

  protected bit(at: number): number {
    const probs = this.probs, s = probs[at];
    let p = s >>> 4, n = s & 15, width = this.rWidth, code = this.rCode, b = 0;
    const bound = Math.imul(width >>> 12, p >>> 4 || 1) >>> 0;
    if (n < 4) ++n;
    if (code < bound) {
      width = bound;
      p += (65535 - p) >> n;
    } else {
      code = (code - bound) >>> 0;
      width = (width - bound) >>> 0;
      p -= p >> n;
      b = 1;
    }
    probs[at] = (p << 4) | n;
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
      const k = at + node, s = probs[k], p = s >>> 4;
      const r = (s & 15) < 4 ? (s & 15) + 1 : 4;
      const bound = Math.imul(width >>> 12, p >>> 4 || 1) >>> 0;
      node <<= 1;
      if (code < bound) {
        width = bound;
        probs[k] = ((p + ((65535 - p) >> r)) << 4) | r;
      } else {
        code = (code - bound) >>> 0;
        width = (width - bound) >>> 0;
        probs[k] = ((p - (p >> r)) << 4) | r;
        node |= 1;
      }
      if (width < 0x1000000) {
        do {
          width = (width << 8) >>> 0;
          code = ((code << 8) | buf[pos++]) >>> 0;
        } while (width < 0x1000000);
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
    const l = this.walk(at, 5) - 32;
    const k = l < 2 ? l : 2;
    const top = this.walk(at + 32 + l * 4, k);
    const rem = l - k;
    if (l < 30) {
      const v = rem > 0 ? (top << rem) | this.raw(rem) : top;
      return (v >>> 1) ^ -(v & 1);
    }
    const v = top * 2 ** rem + this.raw(rem);
    return v & 1 ? -((v + 1) / 2) : v / 2;
  }

  private geometry(ri: number) {
    const c = this.c;
    const prFlags = this.prFlags, prX = this.prX, prY = this.prY, prZ = this.prZ;
    const pt = prFlags & 15, bt = this.beforeFlags & 15;
    let same = 0, q = 0, o = 0, dx = 0, dy = 0, dz = 0;
    if (this.match >= 0) {
      q = this.match & MASK;
      o = (this.match - 1) & MASK;
      dx = this.hx[q] - this.hx[o];
      dy = this.hy[q] - this.hy[o];
      dz = this.hz[q] - this.hz[o];
      const ml = bitLength(this.matched);
      same = this.bit(c.match + this.trail * 8 + (ml < 7 ? ml : 7));
      this.trail = ((this.trail << 1) | same) & 7;
      if (same) ++this.matched;
      else {
        this.matched = 0;
        if (!this.trail) this.match = -1;
      }
    }
    let kind = this.hflags[q] & 0xffff;
    if (!same) {
      const k = this.tree(c.flags + (pt * 16 + bt) * 64, 6);
      kind = k < 63 ? this.recentFlags.at(k) : this.recentFlags.add(this.raw(16));
    }
    const t = kind & 15;
    const flags = ((this.bit(c.tool + t) ? this.raw(16) << 16 : prFlags & 0xffff0000) | kind) >>> 0;
    const twin = same ? q : -1;
    if (!same) {
      const cell = cellOf(prX >> 8, prY >> 8);
      const g = this.guess;
      g[8] = g[9] = g[10] = g[11] = 0;
      let nx = 0, ny = 0;
      const ax = this.d0, ay = this.d1, bx = this.d3, by = this.d4;
      g[2] = ax; g[3] = ay;
      g[4] = -bx; g[5] = -by;
      g[6] = bx; g[7] = by;
      const la = Math.sqrt(ax * ax + ay * ay), lb = Math.sqrt(bx * bx + by * by);
      if (la > 0 && lb > 0) {
        const rx = (ax * bx + ay * by) / (la * lb), ry = (ay * bx - ax * by) / (la * lb);
        g[8] = Math.floor(ax * rx - ay * ry + 0.5);
        g[9] = Math.floor(ax * ry + ay * rx + 0.5);
      }
      const cn = this.corners[cell];
      const near = cn > 0 && cn < this.count && cn > this.count - HISTORY + 2 ? cn : 0;
      if (near > 0) {
        const j = near & MASK, i = (near - 1) & MASK;
        g[10] = this.hx[j] - prX;
        g[11] = this.hy[j] - prY;
        nx = this.hx[j] - this.hx[i];
        ny = this.hy[j] - this.hy[i];
      }
      g[12] = -this.d9; g[13] = -this.d10;
      g[14] = this.d9; g[15] = this.d10;
      g[16] = dx; g[17] = dy;
      const xyPick = this.xyPick, sel = xyPick.best(t);
      const a = Math.abs(by) > Math.abs(bx) ? 1 : 0, b = 1 - a;
      const miss = this.num(c.major + (sel * 16 + xyPick.level) * NUM);
      const da = g[sel * 2 + a] + miss;
      const side = this.side;
      side[0] = g[sel * 2 + b];
      side[1] = side[2] = side[3] = side[4] = 0;
      let wa = a ? ay : ax, wb = b ? ay : ax;
      if (wa) { const v = Math.floor((da * wb) / wa + 0.5); if (Math.abs(v) < 2097152) side[1] = v; }
      wa = a ? by : bx; wb = b ? by : bx;
      if (wa) { const v = Math.floor((da * wb) / wa + 0.5); if (Math.abs(v) < 2097152) side[2] = v; }
      wa = a ? this.d10 : this.d9; wb = b ? this.d10 : this.d9;
      if (wa) { const v = Math.floor((da * wb) / wa + 0.5); if (Math.abs(v) < 2097152) side[3] = v; }
      wa = a ? ny : nx; wb = b ? ny : nx;
      if (wa) { const v = Math.floor((da * wb) / wa + 0.5); if (Math.abs(v) < 2097152) side[4] = v; }
      const minorPick = this.minorPick, s = minorPick.best(t);
      const db = side[s] + this.num(c.minor + ((s * 16 + minorPick.level) * 2 + (miss ? 0 : 1)) * NUM);
      for (let k = 0; k < 5; ++k) minorPick.learn(t, k, Math.abs(db - side[k]));
      dx = a ? db : da;
      dy = a ? da : db;
      for (let k = 0; k < 9; ++k) xyPick.learn(t, k, Math.abs(dx - g[k * 2]) + Math.abs(dy - g[k * 2 + 1]));
      const still = !dx && !dy ? 1 : 0, lift = this.lift;
      lift[1] = -this.lastZ;
      lift[2] = this.lastZ;
      lift[3] = 0;
      if (la > 0) {
        const v = Math.floor((this.d2 * Math.sqrt(dx * dx + dy * dy)) / la + 0.5);
        if (Math.abs(v) < 2097152) lift[3] = v;
      }
      const zs = t * 2 + still, zPick = this.zPick, u = zPick.best(zs);
      dz = lift[u] + this.num(c.z + (zPick.level * 4 + still * 2 + (this.d2 ? 1 : 0)) * NUM);
      for (let k = 0; k < 4; ++k) zPick.learn(zs, k, Math.abs(dz - lift[k]));
      this.corners[cell] = this.count;
    }
    const rx = prX + dx, ry = prY + dy, rz = prZ + dz;
    if (dz) this.lastZ = dz;
    const changed = flags !== prFlags ? 1 : 0;
    const layer = this.prLayer + this.num(c.layer + changed * NUM);
    const key = (flags & 15) | (((flags >>> 8) & 31) << 4) | (((flags >>> 16) & 7) << 9);
    const st = this.readState(key, t, changed, same);
    const at = (t * 2 + changed) * 8;
    const width = this.value(0, this.prWidth, same ? this.hw[q] : 0, same ? this.hw[o] : 0, key, at, changed, same, 0);
    const height = this.value(1, this.prHeight, same ? this.hh[q] : 0, same ? this.hh[o] : 0, key, at, changed, same, 0);
    const high = toFloat(height);
    let bead = high * (toFloat(width) - high * BEAD_CORNER);
    const feed = this.value(2, this.prFeed, same ? this.hf[q] : 0, same ? this.hf[o] : 0, key, at, changed, same, t === 10 && bead > 0 ? bead : 0);
    const diff = (width !== this.prWidth ? 1 : 0) | (height !== this.prHeight ? 2 : 0) | (feed !== this.prFeed ? 4 : 0) | (st !== this.prState ? 8 : 0);
    const line = this.prLine + (same ? this.hline[q] - this.hline[o] : 1) + this.num(c.line + (t * 64 + diff * 4 + changed * 2 + same) * NUM);
    const l = Math.sqrt(dx * dx + dy * dy + dz * dz) / 1000, role = (flags >>> 8) & 31;
    let de = 0, mm3Bits = 0;
    if (t === 10 && l > 0) {
      if (bead <= 0) bead = 1;
      if (same) de = this.hde[q] + this.num(c.deMatch + 16 * NUM);
      else {
        const bl = bitLength(round(l * 1000)) >> 1;
        de = extrusion(((this.flow[role] * bead * l) / this.area) * 1e5) + this.num(c.de + (changed * 8 + (bl < 7 ? bl : 7)) * NUM);
      }
      const by = Math.fround((this.area * de) / 1e5 / l);
      let mm3 = by;
      if (this.bit(c.flow)) {
        mm3 = toFloat(same ? this.hmm3[q] : this.prMm3);
        if (this.bit(c.flow + 1)) {
          mm3 = this.bit(c.flow + 2) ? Math.fround(by * (1 + this.num(c.flowSkew) / 10000)) : toFloat(this.raw(32));
          if (de > 100000 || (de > 2000 && Math.abs(by - mm3) > 0.1 * mm3)) this.area = (mm3 * l) / (de / 1e5);
        }
      }
      mm3Bits = toBits(mm3);
      this.flow[role] = mm3 / bead;
    } else {
      if (same) de = this.hde[q] + this.num(c.deMatch + t * NUM);
      else if (t === 9 && l > 0) {
        let guess = 0;
        const p = Math.sqrt(this.d0 * this.d0 + this.d1 * this.d1);
        if (p > 0 && pt === 9) guess = extrusion((this.prDe * l * 1000) / p);
        de = guess + this.num(c.wipe + (pt === 9 ? NUM : 0));
      } else {
        const k = this.tree(c.retract + (t * 16 + pt) * 64, 6);
        de = k < 63 ? this.recentRetract.at(k) | 0 : this.recentRetract.add(this.num(c.retractNum + t * NUM)) | 0;
      }
      mm3Bits = this.prMm3;
      if (this.bit(c.flowKept + t)) {
        const k = this.tree(c.flowRecent, 6);
        mm3Bits = k < 63 ? this.recentFlow.at(k) : this.recentFlow.add(this.raw(32));
      }
    }
    this.rLine[ri] = line; this.rFlags[ri] = flags; this.rLayer[ri] = layer; this.rState[ri] = st;
    this.rFeed[ri] = feed; this.rWidthA[ri] = width; this.rHeight[ri] = height; this.rMm3[ri] = mm3Bits;
    this.rX[ri] = rx; this.rY[ri] = ry; this.rZ[ri] = rz; this.rDe[ri] = de; this.rTwin[ri] = twin;

    const hi = this.count & MASK;
    this.hx[hi] = rx; this.hy[hi] = ry; this.hz[hi] = rz; this.hde[hi] = de;
    this.hflags[hi] = flags; this.hline[hi] = line; this.hmm3[hi] = mm3Bits;
    this.hw[hi] = width; this.hh[hi] = height; this.hf[hi] = feed;
    this.d10 = this.d7; this.d9 = this.d6;
    this.d7 = this.d4; this.d6 = this.d3;
    this.d4 = this.d1; this.d3 = this.d0;
    this.d0 = dx; this.d1 = dy; this.d2 = dz;
    ++this.count;
    if (this.match >= 0) ++this.match;
    if (this.count >= 4) {
      let h = Math.imul(this.d6, 0x9e3779b1);
      h = Math.imul((h >>> 15) ^ h ^ this.d7, 0x85ebca77);
      h = Math.imul(h ^ this.d3, 0x9e3779b1);
      h = Math.imul((h >>> 15) ^ h ^ this.d4, 0x85ebca77);
      h = Math.imul(h ^ dx, 0x9e3779b1);
      h = Math.imul((h >>> 15) ^ h ^ dy, 0x85ebca77);
      h >>>= 14;
      if (this.match < 0 || !this.matched) {
        const sj = this.sequences[h];
        const j = sj > 0 && sj < this.count && sj > this.count - HISTORY + 2 ? sj : 0;
        if (j > 0 && j !== this.match) {
          this.match = j;
          this.matched = 0;
          this.trail = 7;
        }
      }
      this.sequences[h] = this.count;
    }

    this.beforeFlags = prFlags;
    this.prLine = line; this.prFlags = flags; this.prLayer = layer; this.prState = st;
    this.prFeed = feed; this.prWidth = width; this.prHeight = height; this.prMm3 = mm3Bits;
    this.prX = rx; this.prY = ry; this.prZ = rz; this.prDe = de;
  }

  private readState(key: number, t: number, changed: number, same: number): number {
    const c = this.c, was = this.count === 0 ? 0 : this.prState;
    key = cellOf(was, key) >>> 2;
    let st = was;
    const keyed = this.keyed3;
    if (this.bit(c.stateSame + (changed * 2 + same) * 16 + t)) {
      const k = keyed[key];
      if (k > 0 && k - 1 !== was && !this.bit(c.stateKey + changed)) st = k - 1;
      else if (this.bit(c.stateNew + changed)) {
        const i = this.tree(c.stateRecent, 6);
        st = i < 63 ? this.recentState.at(i) : this.recentState.add(this.raw(32));
        if (st >= this.stateCount) throw new Error('invalid packed moves (state)');
      } else {
        const id = this.stateCount++;
        if (id >= this.states.fan.length) throw new Error('invalid packed moves (states)');
        this.recentState.add(id);
        st = id;
        this.define(id, was);
      }
    }
    keyed[key] = st + 1;
    return st;
  }

  private define(id: number, was: number) {
    const { c, defs } = this, at = id * 8, from = was * 8;
    for (let k = 0; k < 8; ++k) {
      let v = id ? defs[from + k] : 0;
      if (this.bit(c.defSame + k)) {
        const i = this.tree(c.defRecent + k * 64, 6);
        if (i < 63) v = this.recentDef[k].at(i);
        else {
          v = this.bit(c.defWhole + k) ? toBits((whole(toFloat(v), 1000, 1) + this.num(c.defNum + k * NUM)) / 1000) : this.raw(32);
          this.recentDef[k].add(v);
        }
      }
      defs[at + k] = v;
    }
    this.putState(id);
  }

  private value(k: number, was: number, qv: number, ov: number, key: number, at: number, changed: number, same: number, bead: number): number {
    const c = this.c;
    const keyed = k === 0 ? this.keyed0 : k === 1 ? this.keyed1 : this.keyed2;
    const g = keyed[key];
    let v = was, how = 0;
    if (same && qv !== ov) {
      v = qv;
      how = 1;
    } else if (changed && g) {
      v = g;
      how = 2;
    }
    if (this.bit(c.valueSame + k * 256 + at + how * 2 + same)) {
      const i = this.tree(c.valueRecent + (k * 2 + changed) * 64, 6);
      const rec = k === 0 ? this.recentV0 : k === 1 ? this.recentV1 : this.recentV2;
      if (i < 63) v = rec.at(i);
      else {
        v = this.fresh(k, was, bead);
        rec.add(v);
      }
    }
    keyed[key] = v;
    return v;
  }

  private fresh(k: number, was: number, bead: number): number {
    const c = this.c;
    if (!this.bit(c.valueWhole + k)) return this.raw(32);
    if (k < 2) return toBits((whole(toFloat(was), 1e5, 1) + this.num(c.valueNum + k * NUM)) / 1e5);
    let n: number;
    if (bead && !this.bit(c.capped)) n = round(this.cap0 / bead) + this.num(c.capNum);
    else if (bead && !this.bit(c.capped + 1)) {
      const cap = this.cap1;
      n = round(cap / bead) + this.num(c.capNum);
      this.cap1 = this.cap0;
      this.cap0 = cap;
    } else {
      n = whole(toFloat(was), 1000, FEED_UNIT) + this.num(c.valueNum + k * NUM);
      if (bead) this.cap1 = n * bead;
    }
    return toBits((n / 1000) * FEED_UNIT);
  }

  private emit(out: MoveChunk, outOff: number, n: number, count: number, fx: number, fy: number, fz: number, fde: number, fflags: number, fwidth: number, fheight: number, extended: boolean) {
    const { c, rLine, rFlags, rLayer, rState, rFeed, rWidthA, rHeight, rMm3, rX, rY, rZ, rDe, rTwin } = this;
    const { pSpeed, pAccel, pLength, limits, hv, twinPick } = this;
    const base = this.count - n;
    let missed = 0, o = 0;
    for (let i = 0; i < n; ++i) {
      const flags = rFlags[i], t = flags & 15, len = pLength[i], accel = pAccel[i];
      let top = 0, dt = 0;
      this.stops = 0;
      if (len > 0) {
        const v0 = this.v / 100, reach = 2 * accel * len;
        const low = Math.sqrt(Math.max(0, v0 * v0 - reach)), high = Math.sqrt(v0 * v0 + reach);
        const nt = i + 1 < n ? rFlags[i + 1] & 15 : 0;
        const plan = round(Math.max(low, Math.min(high, limits[i], pSpeed[i])) * 100);
        const twin = rTwin[i];
        const told = twin < 0 ? 0 : hv[twin], apart = twin >= 0 && Math.abs(told - plan) > 1 + Math.floor(plan / 2000);
        const how = twin < 0 ? 0 : !apart ? 1 : twinPick.first(0, 1, 0) ? 3 : 2;
        const off = this.num(c.speed + (((t * 16 + nt) * 2 + missed) * 4 + how) * NUM);
        missed = off ? 1 : 0;
        this.v = (how === 3 ? told : plan) + off;
        if (apart) {
          twinPick.learn(0, 0, Math.abs(this.v - plan));
          twinPick.learn(0, 1, Math.abs(this.v - told));
        }
        const v1 = this.v / 100;
        top = this.top(i, v0, v1);
        if (this.bit(c.kind + t)) {
          top = (round(top * 100) + this.num(c.cruise)) / 100;
          this.motion(accel, len, v0, v1, top, t >= 8);
          const inner = this.stops;
          dt = this.took;
          const placed = this.bit(c.placed);
          if (placed) {
            this.stops = this.num(c.inner);
            if (this.stops < 0 || this.stops > 2) throw new Error('invalid packed moves (points)');
            for (let j = 0; j < this.stops; ++j) {
              const at = this.num(c.place) / 250;
              if (j) this.at1 = at;
              else this.at0 = at;
            }
          } else this.stops = inner;
          this.learnLift(i, v0, v1, top);
        } else {
          this.motion(accel, len, v0, v1, top, t >= 8);
          dt = this.took;
        }
      } else this.v += this.num(c.idle + t * NUM);
      dt += this.num(c.time + t * NUM) / 1e4;
      hv[(base + i) & MASK] = Math.max(this.v, 0);
      const stops = this.stops;
      if (o + stops >= count) throw new Error('invalid packed moves (count)');
      const feed = toFloat(rFeed[i]), widthBits = rWidthA[i], heightBits = rHeight[i];
      const width = toFloat(widthBits), height = toFloat(heightBits), mm3 = toFloat(rMm3[i]);
      const lerp = (fflags & 127) === (flags & 127);
      const rx = rX[i], ry = rY[i], rz = rZ[i], rde = rDe[i], rst = rState[i], rline = rLine[i], rlay = rLayer[i];
      const role = flags >>> 8, ext = flags >>> 16, cp = flags >>> 24;
      const fwf = stops && lerp ? toFloat(fwidth) : width;
      const fhf = stops && lerp ? toFloat(fheight) : height;
      for (let j = 0; j <= stops; ++j, ++o) {
        const end = j === stops;
        const s = end ? 1 : (j ? this.at1 : this.at0) / len;
        const w = end || !lerp ? 1 : s;
        const idx = outOff + o;
        const o3 = idx * 3;
        out.pos[o3] = end ? rx / 1000 : (fx + s * (rx - fx)) / 1000;
        out.pos[o3 + 1] = end ? ry / 1000 : (fy + s * (ry - fy)) / 1000;
        out.pos[o3 + 2] = end ? rz / 1000 : (fz + s * (rz - fz)) / 1000;
        out.type[idx] = end ? flags : flags | 0x80;
        out.role[idx] = role;
        out.extruder[idx] = ext;
        out.cp[idx] = cp;
        out.de[idx] = w === 1 ? rde / 1e5 : (fde + w * (rde - fde)) / 1e5;
        out.feed[idx] = feed;
        out.width[idx] = w === 1 ? width : fwf * (1 - w) + width * w;
        out.height[idx] = w === 1 ? height : fhf * (1 - w) + height * w;
        out.mm3[idx] = mm3;
        out.time[idx] = end ? dt : 0;
        out.state[idx] = rst;
        out.gcode[idx] = rline;
        out.layer[idx] = rlay;
        if (this.bit(c.clearSame + ((this.clear === NONE ? 2 : 0) + (end ? 0 : 1)) * 16 + t)) {
          const none = this.clear === NONE;
          if (!none && this.bit(c.clearNone)) this.clear = NONE;
          else this.lastClear = this.clear = this.lastClear + this.num(c.clearNum + (none ? NUM : 0));
        }
        if (extended) {
          out.actual[idx] = end ? this.v / 100 : top;
          out.clearance[idx] = this.clear === NONE ? NaN : this.clear / 500;
        }
      }
      fx = rx; fy = ry; fz = rz; fde = rde; fflags = flags; fwidth = widthBits; fheight = heightBits;
    }
    if (o !== count) throw new Error('invalid packed moves (moves)');
  }

  block(body: Uint8Array, rows: number, out: MoveChunk, extended: boolean, outOff = 0, outCount = out.count) {
    if (rows > MAX_ROWS || rows > outCount) throw new Error('invalid packed moves (rows)');
    this.open(body);
    const fx = this.prX, fy = this.prY, fz = this.prZ, fde = this.prDe, fflags = this.prFlags, fwidth = this.prWidth, fheight = this.prHeight;
    for (let i = 0; i < rows; ++i) this.geometry(i);
    this.plan(rows, fx, fy, fz);
    this.emit(out, outOff, rows, outCount, fx, fy, fz, fde, fflags, fwidth, fheight, extended);
    this.close();
  }

  tail(body: Uint8Array, layers: number, meta: number): { layers: LayerRec[]; meta: Uint8Array } {
    return this.readTail(this.c, body, layers, meta);
  }
}
