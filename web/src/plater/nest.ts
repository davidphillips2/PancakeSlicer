export interface NestMesh { position: ArrayLike<number>; index: ArrayLike<number> | null; matrix: ArrayLike<number> }
export interface NestShape { x: number; y: number; cx: number; cy: number; width: number; height: number; w: number; h: number; pad: number; area: number; solid: Int32Array; grown: Int32Array; longest: number }
export interface NestItem { poses: NestShape[]; id: number }
export interface NestSpot { pose: number; x: number; y: number }
export interface NestBed { width: number; height: number; outline: [number, number][] | null }
export interface NestResult { spots: (NestSpot | null)[]; missed: number; box: [number, number, number, number] }

const EPS = 1e-3;

export const nestCell = (width: number, height: number) => Math.max(0.6, Math.sqrt(width * height) / 450);

function toRuns(grid: Uint8Array, w: number, h: number): Int32Array {
  const runs: number[] = [];
  for (let y = 0; y < h; y++)
    for (let x = 0, row = y * w; x < w; x++) {
      if (!grid[row + x]) continue;
      const first = x;
      while (x < w && grid[row + x]) x++;
      runs.push(y, first, x - first);
    }
  return Int32Array.from(runs);
}

function interleave(runs: Int32Array): Int32Array {
  const out = new Int32Array(runs.length), n = runs.length / 3;
  let o = 0;
  for (const first of [0, 8, 4, 12, 2, 10, 6, 14, 1, 9, 5, 13, 3, 11, 7, 15])
    for (let k = first; k < n; k += 16) { out[o++] = runs[3 * k]; out[o++] = runs[3 * k + 1]; out[o++] = runs[3 * k + 2]; }
  return out;
}

export function nestShape(meshes: NestMesh[], rotZ: number, gap: number, cell: number, most: number, whole = false): NestShape {
  const cos = Math.cos(rotZ), sin = Math.sin(rotZ);
  let x0 = Infinity, y0 = Infinity, x1 = -Infinity, y1 = -Infinity;
  let cx = 0, cy = 0;
  const flat = meshes.map(({ position: p, matrix: m }, k) => {
    const a = cos * m[0] - sin * m[1], b = cos * m[4] - sin * m[5], c = cos * m[8] - sin * m[9], d = cos * m[12] - sin * m[13];
    const e = sin * m[0] + cos * m[1], f = sin * m[4] + cos * m[5], g = sin * m[8] + cos * m[9], i = sin * m[12] + cos * m[13];
    const xy = new Float64Array(p.length / 3 * 2);
    for (let v = 0, o = 0; o < xy.length; v += 3, o += 2) {
      const px = p[v], py = p[v + 1], pz = p[v + 2];
      const x = a * px + b * py + c * pz + d, y = e * px + f * py + g * pz + i;
      xy[o] = x; xy[o + 1] = y;
      if (x < x0) x0 = x;
      if (x > x1) x1 = x;
      if (y < y0) y0 = y;
      if (y > y1) y1 = y;
    }
    if (!k) { cx = (x0 + x1) / 2; cy = (y0 + y1) / 2; }
    return xy;
  });
  const w = Math.max(1, Math.ceil((x1 - x0) / cell - EPS)), h = Math.max(1, Math.ceil((y1 - y0) / cell - EPS));
  if (w > most || h > most) return { x: x0, y: y0, cx, cy, width: x1 - x0, height: y1 - y0, w, h, pad: 0, area: (x1 - x0) * (y1 - y0), solid: new Int32Array(0), grown: new Int32Array(0), longest: 1 };
  const grid = new Uint8Array(w * h), scale = 1 / cell;
  const col = (x: number) => Math.min(w - 1, Math.max(0, Math.floor(x)));
  if (whole) grid.fill(1);
  else meshes.forEach(({ index }, k) => {
    const xy = flat[k], n = index ? index.length : xy.length / 2;
    for (let t = 0; t < n; t += 3) {
      const a = 2 * (index ? index[t] : t), b = 2 * (index ? index[t + 1] : t + 1), c = 2 * (index ? index[t + 2] : t + 2);
      const ax = (xy[a] - x0) * scale, ay = (xy[a + 1] - y0) * scale, bx = (xy[b] - x0) * scale, by = (xy[b + 1] - y0) * scale, cx = (xy[c] - x0) * scale, cy = (xy[c + 1] - y0) * scale;
      const top = Math.max(ay, by, cy), low = Math.min(ay, by, cy);
      const r0 = Math.min(h - 1, Math.floor(low + EPS)), r1 = Math.min(h - 1, Math.max(r0, Math.floor(top - EPS)));
      if (r0 === r1) {
        const from = col(Math.min(ax, bx, cx) + EPS), to = Math.max(from, col(Math.max(ax, bx, cx) - EPS));
        for (let o = r0 * w + from; o <= r0 * w + to; o++) grid[o] = 1;
        continue;
      }
      for (let y = r0; y <= r1; y++) {
        let lo = Infinity, hi = -Infinity;
        for (let s = 0; s < 3; s++) {
          const ux = s === 0 ? ax : s === 1 ? bx : cx, uy = s === 0 ? ay : s === 1 ? by : cy, vx = s === 0 ? bx : s === 1 ? cx : ax, vy = s === 0 ? by : s === 1 ? cy : ay;
          if ((uy < y && vy < y) || (uy > y + 1 && vy > y + 1)) continue;
          const dy = vy - uy;
          let t0 = 0, t1 = 1;
          if (dy !== 0) {
            const p = (y - uy) / dy, q = (y + 1 - uy) / dy;
            t0 = Math.max(0, Math.min(p, q));
            t1 = Math.min(1, Math.max(p, q));
          }
          const p = ux + t0 * (vx - ux), q = ux + t1 * (vx - ux);
          lo = Math.min(lo, p, q);
          hi = Math.max(hi, p, q);
        }
        if (lo > hi) continue;
        const from = col(lo + EPS), to = Math.max(from, col(hi - EPS));
        for (let o = y * w + from; o <= y * w + to; o++) grid[o] = 1;
      }
    }
  });
  const solid = toRuns(grid, w, h);
  let cells = 0, longest = 1;
  for (let i = 2; i < solid.length; i += 3) { cells += solid[i]; longest = Math.max(longest, solid[i]); }
  const reach: number[] = [];
  for (let dy = 0; Math.max(0, dy - 1) * cell < gap; dy++) reach.push(Math.ceil(Math.sqrt(gap * gap - (Math.max(0, dy - 1) * cell) ** 2) / cell));
  const pad = reach.length ? Math.max(reach.length - 1, reach[0]) : 0, W = w + 2 * pad, H = h + 2 * pad;
  const wide = new Uint8Array(W * H);
  for (let i = 0; i < solid.length; i += 3)
    for (let dy = -reach.length + 1; dy < Math.max(1, reach.length); dy++) {
      const r = reach[Math.abs(dy)] ?? 0, o = (solid[i] + pad + dy) * W + pad + solid[i + 1];
      wide.fill(1, o - r, o + solid[i + 2] + r);
    }
  return { x: x0, y: y0, cx, cy, width: x1 - x0, height: y1 - y0, w, h, pad, area: cells * cell * cell, solid: interleave(solid), grown: toRuns(wide, W, H), longest };
}

function orShifted(dst: Int32Array, to: number, src: Int32Array, from: number, stride: number, shift: number) {
  const words = shift >> 5, bits = shift & 31, n = stride - words;
  if (!bits) { for (let i = 0; i < n; i++) dst[to + i] |= src[from + words + i]; return; }
  for (let i = 0; i < n - 1; i++) dst[to + i] |= (src[from + words + i] >>> bits) | (src[from + words + i + 1] << (32 - bits));
  if (n > 0) dst[to + n - 1] |= src[from + words + n - 1] >>> bits;
}

class Occupied {
  readonly levels: number;
  readonly table: Int32Array;
  readonly used: Uint8Array;
  constructor(readonly stride: number, readonly height: number, longest: number) {
    this.levels = 32 - Math.clz32(longest);
    this.table = new Int32Array(stride * height * this.levels);
    this.used = new Uint8Array(height);
  }
  stamp(runs: Int32Array, x: number, y: number) {
    const { stride, levels, table } = this, width = stride * 32;
    for (let i = 0; i < runs.length;) {
      const row = y + runs[i], at = row * levels * stride;
      const inside = row >= 0 && row < this.height;
      for (const line = runs[i]; i < runs.length && runs[i] === line; i += 3) {
        const a = Math.max(0, x + runs[i + 1]), b = Math.min(width - 1, x + runs[i + 1] + runs[i + 2] - 1);
        if (!inside || a > b) continue;
        for (let k = a >> 5; k <= b >> 5; k++)
          table[at + k] |= (k === a >> 5 ? -1 << (a & 31) : -1) & (k === b >> 5 ? -1 >>> (31 - (b & 31)) : -1);
      }
      if (!inside) continue;
      this.used[row] = 1;
      for (let j = 1; j < levels; j++) {
        table.copyWithin(at + j * stride, at + (j - 1) * stride, at + j * stride);
        orShifted(table, at + j * stride, table, at + (j - 1) * stride, stride, 1 << (j - 1));
      }
    }
  }
  block(dst: Int32Array, row: number, x: number, len: number) {
    if (!this.used[row]) return;
    const j = 31 - Math.clz32(len), from = (row * this.levels + j) * this.stride;
    orShifted(dst, 0, this.table, from, this.stride, x);
    if (len !== 1 << j) orShifted(dst, 0, this.table, from, this.stride, x + len - (1 << j));
  }
}

function nextSet(row: Int32Array, from: number): number {
  let i = from >> 5;
  if (i >= row.length) return -1;
  let v = row[i] & (-1 << (from & 31));
  while (!v) { if (++i >= row.length) return -1; v = row[i]; }
  return i * 32 + 31 - Math.clz32(v & -v);
}

function prevSet(row: Int32Array, from: number): number {
  let i = from >> 5, v = row[i] & (-1 >>> (31 - (from & 31)));
  while (!v) { if (--i < 0) return -1; v = row[i]; }
  return i * 32 + 31 - Math.clz32(v);
}

export class Nest {
  readonly W: number;
  readonly H: number;
  readonly stride: number;
  private readonly lattice: Int32Array | null = null;
  private readonly rooms = new Map<NestShape, Int32Array>();
  constructor(readonly bed: NestBed, readonly cell: number) {
    this.W = Math.max(1, Math.floor(bed.width / cell + EPS));
    this.H = Math.max(1, Math.floor(bed.height / cell + EPS));
    this.stride = (this.W + 32) >> 5;
    const { outline } = bed;
    if (!outline) return;
    this.lattice = new Int32Array(this.stride * (this.H + 1));
    for (let y = 0; y <= this.H; y++) {
      const at = Math.min(bed.height - EPS, Math.max(EPS, y * cell)), cross: number[] = [];
      outline.forEach(([ax, ay], k) => {
        const [bx, by] = outline[(k + 1) % outline.length];
        if (ay > at !== by > at) cross.push(ax + (at - ay) / (by - ay) * (bx - ax));
      });
      cross.sort((a, b) => a - b);
      for (let k = 0; k + 1 < cross.length; k += 2)
        for (let x = Math.max(0, Math.ceil(cross[k] / cell - EPS)); x <= Math.min(this.W, cross[k + 1] / cell + EPS); x++) this.lattice[y * this.stride + (x >> 5)] |= 1 << (x & 31);
    }
  }

  private room(p: NestShape): Int32Array {
    let room = this.rooms.get(p);
    if (room) return room;
    const { W, H, stride, lattice } = this, rows = Math.max(0, H - p.h + 1), corner = new Int32Array(stride);
    this.rooms.set(p, room = new Int32Array(rows * stride));
    for (let y = 0; y < rows; y++) {
      const row = room.subarray(y * stride, (y + 1) * stride).fill(-1);
      for (let x = Math.max(0, W - p.w + 1); x < stride * 32; x = (x | 31) + 1) row[x >> 5] &= ~(-1 << (x & 31));
      if (lattice)
        for (const at of [y, y + p.h])
          for (const shift of [0, p.w]) {
            corner.fill(0);
            orShifted(corner, 0, lattice, at * stride, stride, shift);
            for (let k = 0; k < stride; k++) row[k] &= corner[k];
          }
    }
    return room;
  }

  pack(items: NestItem[], order: number[], mode: number, keepGoing = true): NestResult {
    const { W, H, stride, lattice } = this;
    let longest = 1;
    for (const item of items) for (const p of item.poses) longest = Math.max(longest, p.longest);
    const pad = items.reduce((n, item) => item.poses.reduce((m, p) => Math.max(m, p.pad), n), 0);
    const taken = new Occupied((W + 2 * pad + 32) >> 5, H + 2 * pad, longest);
    const blocked = new Int32Array(taken.stride), free = new Int32Array(stride);
    const spots: (NestSpot | null)[] = items.map(() => null), full = new Set<number>(), floor = new Map<number, number>();
    const cx = W / 2, cy = H / 2;
    let x0 = Infinity, y0 = Infinity, x1 = -Infinity, y1 = -Infinity, missed = 0;
    for (const i of order) {
      const { poses, id } = items[i];
      if (full.has(id)) { missed++; continue; }
      const started = x1 > x0, start = mode === 0 && !lattice ? floor.get(id) ?? 0 : 0;
      let best = Infinity, spot: NestSpot | null = null;
      for (let v = 0; v < poses.length; v++) {
        const p = poses[v], last = W - p.w;
        if (last < 0 || p.h > H) continue;
        const room = this.room(p);
        const score = (x: number, y: number) => {
          if (!started && lattice) return Math.hypot(x + p.w / 2 - cx, y + p.h / 2 - cy) + 0.1 * Math.max(p.w, p.h);
          const bw = started ? Math.max(x1, x + p.w) - Math.min(x0, x) : p.w, bh = started ? Math.max(y1, y + p.h) - Math.min(y0, y) : p.h;
          const near = lattice ? Math.abs(x + p.w / 2 - cx) + Math.abs(y + p.h / 2 - cy) : x + y;
          if (mode === 0) return (y + p.h) * 4 + bh + (lattice ? near : x) * 0.01;
          if (mode === 1) return (x + p.w) * 4 + bw + (lattice ? near : y) * 0.01;
          if (mode === 2) return bw * bh + 0.35 * Math.max(bw, bh) ** 2 + near;
          return 1000 * Math.max(bw, bh) + bw * bh * 0.5 + near;
        };
        const clamp = (x: number) => Math.min(last, Math.max(0, x));
        const stops = [...new Set([0, started ? clamp(x0) : 0, started ? clamp(x1 - p.w) : last, clamp(Math.floor(cx - p.w / 2)), last])];
        const rows: [number, number][] = [];
        for (let y = start; y + p.h <= H; y++) {
          let bound = Infinity;
          for (const x of stops) bound = Math.min(bound, score(x, y));
          if (bound < best) rows.push([bound, y]);
        }
        if (mode !== 0 || lattice) rows.sort((a, b) => a[0] - b[0]);
        for (const [bound, y] of rows) {
          if (bound >= best) break;
          free.set(room.subarray(y * stride, (y + 1) * stride));
          let open = free.some((v) => v !== 0);
          blocked.fill(0);
          for (let k = 0; k < p.solid.length && open; k += 3) {
            taken.block(blocked, pad + y + p.solid[k], pad + p.solid[k + 1], p.solid[k + 2]);
            if (k % 24 !== 21) continue;
            open = false;
            for (let j = 0; j < stride; j++) if (free[j] & ~blocked[j]) { open = true; break; }
          }
          if (!open) continue;
          for (let j = 0; j < stride; j++) free[j] &= ~blocked[j];
          for (const stop of stops)
            for (const x of [nextSet(free, stop), prevSet(free, stop)]) {
              if (x < 0) continue;
              const s = score(x, y);
              if (s < best) { best = s; spot = { pose: v, x, y }; }
            }
        }
      }
      if (!spot) {
        full.add(id);
        missed++;
        if (keepGoing) continue;
        break;
      }
      const p = poses[spot.pose];
      if (poses.length === 1) floor.set(id, spot.y);
      taken.stamp(p.grown, pad + spot.x - p.pad, pad + spot.y - p.pad);
      x0 = Math.min(x0, spot.x);
      y0 = Math.min(y0, spot.y);
      x1 = Math.max(x1, spot.x + p.w);
      y1 = Math.max(y1, spot.y + p.h);
      spots[i] = spot;
    }
    return { spots, missed, box: [x0, y0, x1, y1] };
  }

  best(items: NestItem[]): NestResult {
    const by = (key: (p: NestShape) => number) => items.map((_, i) => i).sort((a, b) => key(items[b].poses[0]) - key(items[a].poses[0]) || a - b);
    const area = by((p) => p.area), box = by((p) => p.width * p.height), long = by((p) => Math.max(p.width, p.height));
    const trials: [number[], number][] = [[area, 0], [box, 2], [long, 0], [area, 1], [long, 3], [box, 0]];
    let best = this.pack(items, area, 0), order = area;
    const attempt = (next: number[], mode: number) => {
      const found = this.pack(items, next, mode);
      if (found.missed < best.missed) { best = found; order = next; }
    };
    for (const [next, mode] of trials.slice(1, items.length > 150 ? 2 : items.length > 70 ? 3 : undefined)) if (best.missed) attempt(next, mode);
    for (let round = 0; round < (items.length > 70 ? 1 : 4) && best.missed && items.length <= 150; round++)
      attempt([...order.filter((i) => !best.spots[i]), ...order.filter((i) => best.spots[i])], round);
    return best;
  }
}
