import { allocStates, type LayerRec, type MoveChunk, type States } from './format';

export const HISTORY = 1 << 16, MASK = HISTORY - 1, KEYS = 1 << 16, NONE = -(2 ** 30);
export const CURVE = 1, SCALED = 2, REVERSE = 4, CORNER = 8, SMOOTH = 16;
export const BEAD_CORNER = 0.21460183660255172, START_AREA = 2.405281875;
export const MAX_ROWS = 16384;
const FINE = 1 / 1024;

const word = new Uint32Array(1), real = new Float32Array(word.buffer);
export const toFloat = (v: number) => { word[0] = v; return real[0]; };
export const toBits = (v: number) => { real[0] = v; return word[0]; };
export const round = (v: number) => Math.floor(v + 0.5);
export const bitLength = (v: number) => 32 - Math.clz32(v);
export const cellOf = (a: number, b: number) => (Math.imul(a, 0x9e3779b1) ^ Math.imul(b, 0x85ebca77)) >>> 14;
export const extrusion = (v: number) => (Math.abs(v) < 2 ** 29 ? Math.floor(v + 0.5) : 0);
export const whole = (v: number, scale: number, unit: number) => {
  const x = Math.floor((v / unit) * scale + 0.5);
  return Math.abs(x) < 2 ** 29 ? x : 0;
};
export const length = (x: number, y: number, z: number) => {
  const a = x * FINE, b = y * FINE, c = z * FINE;
  return Math.sqrt(a * a + b * b + c * c) * 1024;
};

export class Recent {
  v: Uint32Array;
  constructor(buffer = new ArrayBuffer(256), offset = 0) {
    this.v = new Uint32Array(buffer, offset, 64);
  }
  at(k: number) {
    const v = this.v, value = v[k];
    for (; k > 0; --k) v[k] = v[k - 1];
    v[0] = value;
    return value;
  }
  add(value: number) {
    const v = this.v;
    let k = v[63] < 63 ? v[63]++ : 62;
    for (; k > 0; --k) v[k] = v[k - 1];
    v[0] = value;
    return value;
  }
}

export abstract class PackedBase {
  states: States;
  stateCount = 0;
  protected buf: Uint8Array = new Uint8Array(0);
  protected pos = 0;
  protected rWidth = 0;
  protected rCode = 0;
  protected mode: number;
  protected smooth = 0.5;
  protected eased = false;
  protected defs: Uint32Array;
  protected defFloats: Float32Array;

  protected jx = 9;
  protected jz = 0;
  protected je = 0;
  protected zAccel = 1e9;
  protected lastX = 0;
  protected lastY = 0;
  protected v = 0;

  protected rLine = new Uint32Array(MAX_ROWS);
  protected rFlags = new Uint32Array(MAX_ROWS);
  protected rLayer = new Uint32Array(MAX_ROWS);
  protected rState = new Uint32Array(MAX_ROWS);
  protected rFeed = new Uint32Array(MAX_ROWS);
  protected rWidthA = new Uint32Array(MAX_ROWS);
  protected rHeight = new Uint32Array(MAX_ROWS);
  protected rMm3 = new Uint32Array(MAX_ROWS);
  protected rX = new Int32Array(MAX_ROWS);
  protected rY = new Int32Array(MAX_ROWS);
  protected rZ = new Int32Array(MAX_ROWS);
  protected rDe = new Int32Array(MAX_ROWS);
  protected rTwin = new Int32Array(MAX_ROWS);

  protected pSpeed = new Float64Array(MAX_ROWS);
  protected pAccel = new Float64Array(MAX_ROWS);
  protected pLength = new Float64Array(MAX_ROWS);
  protected pSafe = new Float64Array(MAX_ROWS);
  protected pCruise = new Float64Array(MAX_ROWS);
  protected pSmooth = new Float64Array(MAX_ROWS);
  protected pX = new Float64Array(MAX_ROWS);
  protected pY = new Float64Array(MAX_ROWS);
  protected pZ = new Float64Array(MAX_ROWS);
  protected pE = new Float64Array(MAX_ROWS);
  protected pJx = new Float64Array(MAX_ROWS);
  protected pJz = new Float64Array(MAX_ROWS);
  protected pJe = new Float64Array(MAX_ROWS);
  protected limits = new Float64Array(MAX_ROWS);
  protected energy = new Float64Array(MAX_ROWS);
  protected at0 = 0;
  protected at1 = 0;
  protected stops = 0;
  protected took = 0;

  constructor(mode: number, stateCount: number) {
    this.mode = mode;
    this.defs = new Uint32Array((stateCount + 1) * 8);
    this.defFloats = new Float32Array(this.defs.buffer);
    this.states = allocStates(stateCount);
  }

  protected abstract bit(at: number): number;
  protected abstract num(at: number): number;
  protected abstract tree(at: number, n: number): number;
  abstract block(body: Uint8Array, rows: number, out: MoveChunk, extended: boolean, outOff?: number, outCount?: number): void;
  abstract tail(body: Uint8Array, layers: number, meta: number): { layers: LayerRec[]; meta: Uint8Array };

  protected open(body: Uint8Array) {
    this.buf = body;
    this.rWidth = 0xffffffff;
    this.rCode = ((body[0] << 24) | (body[1] << 16) | (body[2] << 8) | body[3]) >>> 0;
    this.pos = 4;
  }

  protected close() {
    if (this.pos > this.buf.length) throw new Error('invalid packed moves (length)');
  }

  protected raw(n: number): number {
    let high = 0;
    if (n > 12) {
      high = this.raw(n - 12) * 4096;
      n = 12;
    }
    if (!n) return 0;
    let width = this.rWidth >>> n, code = this.rCode;
    const most = (1 << n) - 1;
    let v = (code / width) >>> 0;
    if (v > most) v = most;
    code = (code - v * width) >>> 0;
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
    return high + v;
  }

  protected putState(id: number) {
    const { defs, defFloats: f, states: s } = this, at = id * 8;
    s.fan[id] = f[at]; s.temp[id] = f[at + 1]; s.pa[id] = f[at + 2]; s.accel[id] = f[at + 3]; s.jerk[id] = f[at + 4]; s.printZ[id] = f[at + 5];
    s.label[id] = defs[at + 6];
    s.shell[id] = defs[at + 7];
    s.band[id] = defs[at + 7] >>> 8;
    s.patch[id] = defs[at + 7] >>> 16;
  }

  protected readTail(c: { layerID: number; layerFirst: number; layerWhole: number; layerZ: number; meta: number }, body: Uint8Array, layers: number, meta: number): { layers: LayerRec[]; meta: Uint8Array } {
    const list: LayerRec[] = [], bytes = new Uint8Array(meta);
    this.open(body);
    let id = 0, first = 0, n = 0;
    for (let i = 0; i < layers; ++i) {
      id += this.num(c.layerID);
      first += this.num(c.layerFirst);
      const z = this.bit(c.layerWhole) ? Math.fround((n += this.num(c.layerZ)) / 1e6) : toFloat(this.raw(32));
      list.push({ id, first, z });
    }
    for (let i = 0; i < meta; ++i) bytes[i] = this.tree(c.meta, 8);
    this.close();
    return { layers: list, meta: bytes };
  }

  protected plan(n: number, fx: number, fy: number, fz: number) {
    const { rX, rY, rZ, rDe, rFlags, rFeed, rState, mode, smooth, defFloats } = this;
    const { pSpeed, pAccel, pLength, pSafe, pCruise, pSmooth, pX, pY, pZ, pE, pJx, pJz, pJe, limits } = this;
    let lastX = this.lastX, lastY = this.lastY;
    for (let i = 0; i < n; ++i) {
      const rx = rX[i], ry = rY[i], rz = rZ[i];
      const dx = rx - fx, dy = ry - fy, dz = rz - fz;
      fx = rx; fy = ry; fz = rz;
      const st = rState[i] * 8;
      const accel = defFloats[st + 3], jerk = defFloats[st + 4];
      let speed = toFloat(rFeed[i]);
      let pa = accel, pl = 0, psafe = 0, pcruise = 0, psmooth = 0, px = 0, py = 0, pz = 0, pe = 0;
      const de = rDe[i];
      const l = length(dx, dy, dz) / 1000;
      if (l > 0) {
        pl = l;
        px = dx / 1000 / l;
        py = dy / 1000 / l;
        pz = dz / 1000 / l;
        pe = de / 1e5 / l;
      } else if (de && (rFlags[i] & 127) !== 3) {
        pl = Math.abs(de) / 1e5;
        pe = de < 0 ? -1 : 1;
      }
      if (!(speed > 0 && accel > 0 && jerk >= 0)) pl = 0;
      if (!pl) {
        pLength[i] = 0;
        continue;
      }
      if (mode & CURVE) {
        const flat = Math.sqrt(px * px + py * py), was = Math.sqrt(lastX * lastX + lastY * lastY);
        if (flat > 0 && was > 0) {
          const tx = px / flat - lastX / was, ty = py / flat - lastY / was;
          const turn = Math.sqrt(tx * tx + ty * ty);
          if (turn < 0.5 && turn > 1e-5) speed = Math.min(speed, Math.sqrt((accel * l * flat) / turn));
        }
      }
      if (!l) this.je = jerk;
      else if (dx || dy) this.jx = jerk;
      else this.jz = jerk;
      if (dz) pa = Math.min(accel, this.zAccel / Math.abs(pz));
      const jx = this.jx, jz = this.jz, je = this.je;
      speed = Math.max(Math.floor(speed * 100 + 0.5), 1) / 100;
      if (!(mode & CORNER)) {
        psafe = speed;
        let u = Math.abs(px);
        if (u * speed > jx) psafe = Math.min(psafe, mode & SCALED ? jx / u : jx);
        u = Math.abs(py);
        if (u * speed > jx) psafe = Math.min(psafe, mode & SCALED ? jx / u : jx);
        u = Math.abs(pz);
        if (u * speed > jz) psafe = Math.min(psafe, mode & SCALED ? jz / u : jz);
        u = Math.abs(pe);
        if (u * speed > je) psafe = Math.min(psafe, mode & SCALED ? je / u : je);
      }
      pcruise = speed;
      psmooth = Math.min(pa, accel * smooth);
      pSpeed[i] = speed; pAccel[i] = pa; pLength[i] = pl; pSafe[i] = psafe; pCruise[i] = pcruise; pSmooth[i] = psmooth;
      pX[i] = px; pY[i] = py; pZ[i] = pz; pE[i] = pe; pJx[i] = jx; pJz[i] = jz; pJe[i] = je;
      lastX = px; lastY = py;
    }
    this.lastX = lastX; this.lastY = lastY;
    let next = -1;
    for (let i = n - 1; i >= 0; --i) {
      if (!pLength[i]) continue;
      limits[i] = next < 0 ? pSafe[i] : this.junction(i, next);
      next = i;
    }
    if (this.eased) this.smoothCruise(n);
    next = -1;
    for (let i = n - 1; i >= 0; --i) {
      if (!pLength[i]) continue;
      if (next >= 0) {
        const ln = limits[next];
        limits[i] = Math.min(limits[i], Math.sqrt(ln * ln + 2 * pAccel[next] * pLength[next]));
      }
      next = i;
    }
  }

  protected smoothCruise(n: number) {
    const { pLength, pSmooth, pCruise, limits, energy: at } = this;
    let from = ((this.v / 100) * this.v) / 100, was = from;
    for (let i = 0; i < n; ++i) {
      const len = pLength[i];
      if (len) {
        const lim = limits[i];
        at[i] = was = Math.min(lim * lim, was + 2 * len * pSmooth[i]);
      }
    }
    let last = 0;
    for (let i = n - 1; i >= 0; --i) {
      const len = pLength[i];
      if (!len) continue;
      at[i] = Math.min(at[i], last);
      last = at[i] + 2 * len * pSmooth[i];
    }
    for (let i = 0; i < n; ++i) {
      const len = pLength[i];
      if (!len) continue;
      pCruise[i] = Math.min(pCruise[i], Math.sqrt(0.5 * (from + at[i]) + len * pSmooth[i]));
      from = at[i];
    }
  }

  protected junction(pi: number, qi: number): number {
    const { pSpeed, pAccel, pLength, pSafe, pX, pY, pZ, pE, pJx, pJz, pJe } = this;
    if (this.mode & CORNER) {
      const pe = pE[pi], qe = pE[qi];
      const np = pX[pi] || pY[pi] || pZ[pi] ? Math.sqrt(1 + pe * pe) : 1;
      const nq = pX[qi] || pY[qi] || pZ[qi] ? Math.sqrt(1 + qe * qe) : 1;
      let turn = -(pX[pi] * pX[qi] + pY[pi] * pY[qi] + pZ[pi] * pZ[qi] + pe * qe) / (np * nq);
      if (turn > 0.999999) return 0;
      if (turn < -0.999999) turn = -0.999999;
      const s = Math.sqrt(0.5 * (1 - turn)), c = Math.sqrt(0.5 * (1 + turn)), quarter = (0.25 * s) / c;
      const pa = pAccel[pi], qa = pAccel[qi], qjx = pJx[qi];
      let v = (((qjx * qjx * 0.41421356237309515) / qa) * Math.min(pa, qa) * s) / (1 - s);
      const ps = pSpeed[pi], qs = pSpeed[qi];
      v = Math.min(v, 2 * pLength[qi] * qa * quarter, 2 * pLength[pi] * pa * quarter, qs * qs, ps * ps);
      const e = Math.abs(qe - pe);
      if (e > 0) v = Math.min(v, 1 / (e * e));
      return Math.sqrt(v);
    }
    let v = Math.min(pSpeed[pi], pSpeed[qi]), keep = 1;
    const qs = pSpeed[qi], rev = this.mode & REVERSE;
    const a0 = v * pX[pi], b0 = qs * pX[qi];
    let j0 = Math.abs(b0 - a0); if (rev && a0 * b0 < 0) j0 = Math.max(Math.abs(a0), Math.abs(b0));
    if (j0 * keep > pJx[qi]) keep *= pJx[qi] / (j0 * keep);
    const a1 = v * pY[pi], b1 = qs * pY[qi];
    let j1 = Math.abs(b1 - a1); if (rev && a1 * b1 < 0) j1 = Math.max(Math.abs(a1), Math.abs(b1));
    if (j1 * keep > pJx[qi]) keep *= pJx[qi] / (j1 * keep);
    const a2 = v * pZ[pi], b2 = qs * pZ[qi];
    let j2 = Math.abs(b2 - a2); if (rev && a2 * b2 < 0) j2 = Math.max(Math.abs(a2), Math.abs(b2));
    if (j2 * keep > pJz[qi]) keep *= pJz[qi] / (j2 * keep);
    const a3 = v * pE[pi], b3 = qs * pE[qi];
    let j3 = Math.abs(b3 - a3); if (rev && a3 * b3 < 0) j3 = Math.max(Math.abs(a3), Math.abs(b3));
    if (j3 * keep > pJe[qi]) keep *= pJe[qi] / (j3 * keep);
    v *= keep;
    return pSafe[pi] > v * 0.99 && pSafe[qi] > v * 0.99 ? pSafe[qi] : v;
  }

  protected motion(accel: number, len: number, v0: number, v1: number, top: number, moving: boolean) {
    const up = (top * top - v0 * v0) / (2 * accel), down = (top * top - v1 * v1) / (2 * accel);
    this.took = (top - v0) / accel + (top - v1) / accel + Math.max(0, len - up - down) / top;
    this.stops = 0;
    if (!moving) return;
    if (up > 1e-4 && up < len - 1e-4) {
      this.at0 = up;
      this.stops = 1;
    }
    if (down > 1e-4 && len - down > Math.min(up, len) + 1e-4) {
      if (this.stops) this.at1 = len - down;
      else this.at0 = len - down;
      ++this.stops;
    }
  }

  protected top(i: number, v0: number, v1: number) {
    const top = Math.max(v0, v1, Math.min(this.pCruise[i], Math.sqrt(this.pAccel[i] * this.pLength[i] + (v0 * v0 + v1 * v1) / 2)));
    return top <= 0 ? 0.01 : top;
  }

  protected learnLift(i: number, v0: number, v1: number, top: number) {
    if (!this.pX[i] && !this.pY[i] && this.pZ[i] && this.stops > 0 && top > v0 + 1 && top > v1 + 1 && top < this.pSpeed[i] - 1) {
      const a = round((top * top - (v0 * v0 + v1 * v1) / 2) / this.pLength[i] / 10) * 10;
      if (a > 0) this.zAccel = a;
    }
  }
}
