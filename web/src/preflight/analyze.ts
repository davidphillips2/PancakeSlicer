import { buildBvh, raycastBvh } from '../plater/bvh';

export interface AnalyzeIn {
  positions: Float32Array;
  index: Uint32Array;
  matrix: ArrayLike<number>;
  firstLayer: number;
  threshold: number;
  waves: boolean;
}

export interface Region {
  tris: Uint32Array;
  area: number;
  reach: number;
  bridge: boolean;
}

export interface Analysis {
  height: number;
  contact: number;
  floating: { tris: Uint32Array; area: number }[];
  overhangs: Region[];
}

function sectionArea(W: Float32Array, index: Uint32Array, N: Float32Array, z: number): number {
  let area = 0;
  const pts: number[] = [];
  for (let t = 0, T = index.length / 3; t < T; t++) {
    pts.length = 0;
    for (let e = 0; e < 3; e++) {
      const a = 3 * index[3 * t + e], b = 3 * index[3 * t + ((e + 1) % 3)];
      const za = W[a + 2] - z, zb = W[b + 2] - z;
      if ((za < 0) === (zb < 0)) continue;
      const s = za / (za - zb);
      pts.push(W[a] + s * (W[b] - W[a]), W[a + 1] + s * (W[b + 1] - W[a + 1]));
    }
    if (pts.length !== 4) continue;
    let [px, py, qx, qy] = pts;
    if ((qx - px) * -N[3 * t + 1] + (qy - py) * N[3 * t] < 0) [px, py, qx, qy] = [qx, qy, px, py];
    area += (px * qy - qx * py) / 2;
  }
  return Math.max(0, area);
}

class Grid {
  private cells = new Map<number, number[]>();
  private cell: number;
  constructor(cell: number) { this.cell = cell; }
  private key = (i: number, j: number) => (i + 32768) * 65536 + (j + 32768);
  add(x: number, y: number) {
    const k = this.key(Math.floor(x / this.cell), Math.floor(y / this.cell));
    const l = this.cells.get(k);
    if (l) l.push(x, y);
    else this.cells.set(k, [x, y]);
  }
  get empty() { return this.cells.size === 0; }
  nearest(x: number, y: number, far: number, accept?: (px: number, py: number) => boolean): [number, number, number] | null {
    const ci = Math.floor(x / this.cell), cj = Math.floor(y / this.cell);
    let best = far * far, bx = 0, by = 0, found = false;
    for (let r = 0; r * this.cell <= far + this.cell; r++) {
      if (found && (r - 1) * this.cell > Math.sqrt(best)) break;
      for (let i = ci - r; i <= ci + r; i++)
        for (let j = cj - r; j <= cj + r; j++) {
          if (Math.max(Math.abs(i - ci), Math.abs(j - cj)) !== r) continue;
          const l = this.cells.get(this.key(i, j));
          if (!l) continue;
          for (let k = 0; k < l.length; k += 2) {
            const d = (l[k] - x) ** 2 + (l[k + 1] - y) ** 2;
            if (d < best && (!accept || accept(l[k], l[k + 1]))) (best = d), (bx = l[k]), (by = l[k + 1]), (found = true);
          }
        }
    }
    return found ? [Math.sqrt(best), bx, by] : null;
  }
}

const FAR = 80;

function samples(W: Float32Array, index: Uint32Array, t: number, step: number, at: (x: number, y: number, z: number, w: number) => void) {
  const a = 3 * index[3 * t], b = 3 * index[3 * t + 1], c = 3 * index[3 * t + 2];
  const ab = [W[b] - W[a], W[b + 1] - W[a + 1], W[b + 2] - W[a + 2]], ac = [W[c] - W[a], W[c + 1] - W[a + 1], W[c + 2] - W[a + 2]];
  const area = Math.hypot(ab[1] * ac[2] - ab[2] * ac[1], ab[2] * ac[0] - ab[0] * ac[2], ab[0] * ac[1] - ab[1] * ac[0]) / 2;
  const n = Math.max(1, Math.min(24, Math.ceil(Math.max(Math.hypot(...ab), Math.hypot(...ac)) / step)));
  const w = area / (n * n);
  const put = (u: number, v: number) => at(W[a] + u * ab[0] + v * ac[0], W[a + 1] + u * ab[1] + v * ac[1], W[a + 2] + u * ab[2] + v * ac[2], w);
  for (let i = 0; i < n; i++)
    for (let j = 0; i + j < n; j++) {
      put((i + 1 / 3) / n, (j + 1 / 3) / n);
      if (i + j < n - 1) put((i + 2 / 3) / n, (j + 2 / 3) / n);
    }
}

function welded(P: Float32Array, index: Uint32Array): Uint32Array {
  const bits = new Uint32Array(Float32Array.from(P, (v) => v + 0).buffer), V = P.length / 3;
  let size = 1;
  while (size < V * 2) size *= 2;
  const slots = new Int32Array(size).fill(-1), same = new Uint32Array(V);
  for (let v = 0; v < V; v++) {
    const x = bits[3 * v], y = bits[3 * v + 1], z = bits[3 * v + 2];
    let h = Math.imul(x, 0x9e3779b1) ^ Math.imul(y, 0x85ebca6b) ^ Math.imul(z, 0xc2b2ae35);
    h = (h ^ (h >>> 15)) & (size - 1);
    while (slots[h] >= 0 && (bits[3 * slots[h]] !== x || bits[3 * slots[h] + 1] !== y || bits[3 * slots[h] + 2] !== z)) h = (h + 1) & (size - 1);
    if (slots[h] < 0) slots[h] = v;
    same[v] = slots[h];
  }
  return index.map((v) => same[v]);
}

function oriented(P: ArrayLike<number>, index: Uint32Array): { index: Uint32Array; across: Int32Array } {
  const T = index.length / 3, out = Uint32Array.from(index), V = P.length / 3;
  const key = (a: number, b: number) => (a < b ? a * V + b : b * V + a);
  const edges = new Map<number, number>(), across = new Int32Array(3 * T).fill(-1), crowded = new Set<number>();
  for (let h = 0; h < 3 * T; h++) {
    const k = key(index[h], index[h - (h % 3) + ((h + 1) % 3)]), other = edges.get(k);
    if (other === undefined) edges.set(k, h);
    else if (across[other] < 0 && !crowded.has(k)) (across[other] = h), (across[h] = other);
    else {
      crowded.add(k);
      if (across[other] >= 0) (across[across[other]] = -1), (across[other] = -1);
    }
  }
  const flipped = new Uint8Array(T), seen = new Uint8Array(T);
  for (let s0 = 0; s0 < T; s0++) {
    if (seen[s0]) continue;
    const part: number[] = [s0];
    seen[s0] = 1;
    let vol = 0;
    for (let q = 0; q < part.length; q++) {
      const t = part[q], a = 3 * index[3 * t], b = 3 * index[3 * t + 1], c = 3 * index[3 * t + 2];
      const six = P[a] * (P[b + 1] * P[c + 2] - P[b + 2] * P[c + 1]) - P[a + 1] * (P[b] * P[c + 2] - P[b + 2] * P[c]) + P[a + 2] * (P[b] * P[c + 1] - P[b + 1] * P[c]);
      vol += flipped[t] ? -six : six;
      for (let e = 0; e < 3; e++) {
        const h = 3 * t + e, o = across[h];
        if (o < 0) continue;
        const n = Math.floor(o / 3);
        if (seen[n]) continue;
        seen[n] = 1;
        flipped[n] = index[h] === index[o] ? 1 - flipped[t] : flipped[t];
        part.push(n);
      }
    }
    if (vol < 0) for (const t of part) flipped[t] = 1 - flipped[t];
  }
  for (let t = 0; t < T; t++) {
    if (!flipped[t]) continue;
    out[3 * t + 1] = index[3 * t + 2], out[3 * t + 2] = index[3 * t + 1];
    const [x, y, z] = [across[3 * t], across[3 * t + 1], across[3 * t + 2]];
    across[3 * t] = z, across[3 * t + 1] = y, across[3 * t + 2] = x;
  }
  return { index: out, across: across.map((h) => (h < 0 ? -1 : Math.floor(h / 3))) };
}


function floatingParts(W: Float32Array, index: Uint32Array, N: Float32Array, A: Float32Array, firstLayer: number, inside: (x: number, y: number, z: number) => boolean) {
  const V = W.length / 3, T = index.length / 3;
  const start = new Uint32Array(V + 1);
  for (const v of index) start[v + 1]++;
  for (let v = 0; v < V; v++) start[v + 1] += start[v];
  const fill = start.slice(), around = new Uint32Array(3 * T);
  for (let h = 0; h < 3 * T; h++) around[fill[index[h]]++] = Math.floor(h / 3);
  const order = new Uint32Array(V);
  for (let v = 0; v < V; v++) order[v] = v;
  order.sort((a, b) => W[3 * a + 2] - W[3 * b + 2] || a - b);
  const rank = new Uint32Array(V);
  order.forEach((v, i) => (rank[v] = i));
  const parent = new Int32Array(V).fill(-1), held = new Uint8Array(V), foot = new Float64Array(V), birth = new Float32Array(V), high = new Float32Array(V), first = new Int32Array(V).fill(-1), last = new Int32Array(V).fill(-1), next = new Int32Array(T).fill(-1);
  const find = (v: number) => {
    while (parent[v] !== v) v = parent[v] = parent[parent[v]];
    return v;
  };
  const out: { tris: Uint32Array; area: number }[] = [];
  const report = (r: number) => {
    const tall = high[r] - birth[r];
    if (held[r] || tall < 0.2 || !(foot[r] >= 2 || (foot[r] >= 0.25 && tall >= 2))) return;
    const tris: number[] = [];
    for (let t = first[r]; t >= 0; t = next[t]) if (N[3 * t + 2] < 0) tris.push(t);
    const below = birth[r] - 0.1;
    for (const t of tris) {
      const c = [0, 0];
      for (let k = 0; k < 3; k++) {
        const v = 3 * index[3 * t + k];
        (c[0] += W[v] / 3), (c[1] += W[v + 1] / 3);
        if (W[v + 2] < birth[r] + 0.3 && inside(W[v], W[v + 1], below)) return;
      }
      if (W[3 * index[3 * t] + 2] < birth[r] + 0.3 && inside(c[0], c[1], below)) return;
    }
    out.push({ tris: Uint32Array.from(tris), area: foot[r] });
  };
  for (const v of order) {
    if (start[v] === start[v + 1]) continue;
    let r = -1, down = 0;
    for (let i = start[v]; i < start[v + 1]; i++) {
      const t = around[i];
      down += N[3 * t + 2] * A[t];
      for (let k = 0; k < 3; k++) {
        const u = index[3 * t + k];
        if (rank[u] >= rank[v]) continue;
        const q = find(u);
        if (r < 0) r = q;
        else if (q !== r) {
          if (held[q] !== held[r]) {
            high[q] = high[r] = W[3 * v + 2];
            report(held[q] ? r : q);
          }
          parent[q] = r;
          held[r] |= held[q];
          birth[r] = Math.min(birth[r], birth[q]);
          foot[r] += foot[q];
          if (first[q] >= 0) {
            if (first[r] < 0) first[r] = first[q];
            else next[last[r]] = first[q];
            last[r] = last[q];
          }
        }
      }
    }
    if (r < 0) (r = v), (birth[v] = W[3 * v + 2]), (held[v] = down >= 0 || W[3 * v + 2] < firstLayer ? 1 : 0);
    parent[v] = r;
    high[r] = W[3 * v + 2];
    for (let i = start[v]; i < start[v + 1]; i++) {
      const t = around[i];
      if (rank[index[3 * t]] > rank[v] || rank[index[3 * t + 1]] > rank[v] || rank[index[3 * t + 2]] > rank[v]) continue;
      foot[r] += A[t] * Math.max(0, -N[3 * t + 2]);
      if (first[r] < 0) first[r] = t;
      else next[last[r]] = t;
      last[r] = t;
    }
  }
  for (const v of order) if (parent[v] === v) report(v);
  return out;
}

const FLAT = -Math.cos((10 * Math.PI) / 180);

export function analyze(inp: AnalyzeIn): Analysis {
  const { positions: P, matrix: m, firstLayer, waves } = inp;
  const { index, across } = oriented(P, welded(P, inp.index));
  const V = P.length / 3, T = index.length / 3;
  const W = new Float32Array(P.length);
  let zMin = Infinity, zMax = -Infinity;
  for (let i = 0; i < V; i++) {
    const x = P[3 * i], y = P[3 * i + 1], z = P[3 * i + 2];
    W[3 * i] = m[0] * x + m[4] * y + m[8] * z + m[12];
    W[3 * i + 1] = m[1] * x + m[5] * y + m[9] * z + m[13];
    const wz = (W[3 * i + 2] = m[2] * x + m[6] * y + m[10] * z + m[14]);
    zMin = Math.min(zMin, wz), zMax = Math.max(zMax, wz);
  }
  for (let i = 0; i < V; i++) W[3 * i + 2] -= zMin;
  const height = zMax - zMin;
  const N = new Float32Array(T * 3), A = new Float32Array(T);
  for (let t = 0; t < T; t++) {
    const a = 3 * index[3 * t], b = 3 * index[3 * t + 1], c = 3 * index[3 * t + 2];
    const ux = W[b] - W[a], uy = W[b + 1] - W[a + 1], uz = W[b + 2] - W[a + 2];
    const vx = W[c] - W[a], vy = W[c + 1] - W[a + 1], vz = W[c + 2] - W[a + 2];
    const nx = uy * vz - uz * vy, ny = uz * vx - ux * vz, nz = ux * vy - uy * vx, l = Math.hypot(nx, ny, nz);
    A[t] = l / 2;
    if (l > 0) (N[3 * t] = nx / l), (N[3 * t + 1] = ny / l), (N[3 * t + 2] = nz / l);
  }
  const top = (t: number) => Math.max(W[3 * index[3 * t] + 2], W[3 * index[3 * t + 1] + 2], W[3 * index[3 * t + 2] + 2]);

  let flat = 0;
  for (let t = 0; t < T; t++) if (top(t) < 1e-3 && Math.abs(N[3 * t + 2]) > 0.99) flat += A[t];
  const contact = Math.max(sectionArea(W, index, N, firstLayer / 2 + 1e-5), flat);

  const bvh = buildBvh(W, index);
  const downward = [0, 0, -1], probe = [0, 0, 0], hit = { tri: -1 };
  const inside = (x: number, y: number, z: number) => {
    (probe[0] = x), (probe[1] = y), (probe[2] = z);
    let wound = 0;
    for (let i = 0; i < 64; i++) {
      hit.tri = -1;
      const d = raycastBvh(bvh, W, index, probe, downward, Infinity, hit);
      if (!(d < Infinity)) break;
      wound += N[3 * hit.tri + 2] < 0 ? 1 : -1;
      probe[2] -= d + 1e-3;
    }
    return wound > 0;
  };
  const floating = floatingParts(W, index, N, A, firstLayer, inside);

  const limit = -Math.cos((inp.threshold * Math.PI) / 180);
  const inRegion = new Uint8Array(T), waved = (t: number) => waves && N[3 * t + 2] < FLAT;
  for (const part of floating) for (const t of part.tris) inRegion[t] = 2;
  const parent = new Int32Array(V).fill(-1);
  const find = (v: number) => {
    while (parent[v] !== v) v = parent[v] = parent[parent[v]];
    return v;
  };
  for (let t = 0; t < T; t++) {
    if (inRegion[t] || !(N[3 * t + 2] < limit) || top(t) < firstLayer || waved(t)) continue;
    inRegion[t] = 1;
    for (let k = 0; k < 3; k++) if (parent[index[3 * t + k]] < 0) parent[index[3 * t + k]] = index[3 * t + k];
    const r = find(index[3 * t]);
    parent[find(index[3 * t + 1])] = r;
    parent[find(index[3 * t + 2])] = r;
  }
  const groups = new Map<number, number[]>();
  for (let t = 0; t < T; t++) if (inRegion[t] === 1) {
    const r = find(index[3 * t]);
    const g = groups.get(r);
    if (g) g.push(t);
    else groups.set(r, [t]);
  }
  const overhangs: Region[] = [];
  for (const g of groups.values()) {
    let area = 0;
    for (const t of g) area += A[t];
    if (area < 4) continue;
    const grid = new Grid(2);
    for (const t of g)
      for (let e = 0; e < 3; e++) {
        const n = across[3 * t + e];
        if (n >= 0 && inRegion[n] === 1) continue;
        const a = 3 * index[3 * t + e], b = 3 * index[3 * t + ((e + 1) % 3)], c = 3 * index[3 * t + ((e + 2) % 3)];
        const low = Math.min(W[a + 2], W[b + 2]);
        const carried = n >= 0 && (waved(n) || [0, 1, 2].some((k) => W[3 * index[3 * n + k] + 2] < low - 1e-3));
        const ex = W[b] - W[a], ey = W[b + 1] - W[a + 1], len = Math.hypot(ex, ey);
        let ox = -ey / (len || 1), oy = ex / (len || 1);
        if ((W[c] - W[a]) * ox + (W[c + 1] - W[a + 1]) * oy > 0) (ox = -ox), (oy = -oy);
        const steps = Math.max(1, Math.ceil(len / 0.5));
        for (let i = 0; i <= steps; i++) {
          const x = W[a] + (ex * i) / steps, y = W[a + 1] + (ey * i) / steps, z = W[a + 2] + ((W[b + 2] - W[a + 2]) * i) / steps;
          if (carried || z < firstLayer || (len > 0 && (inside(x + 0.3 * ox, y + 0.3 * oy, z - 0.5) || inside(x + 0.8 * ox, y + 0.8 * oy, z - 0.5)))) grid.add(x, y);
        }
      }
    if (grid.empty) continue;
    const pts: number[] = [];
    for (const t of g) samples(W, index, t, area > 4000 ? 2 : 1, (x, y, _z, w) => pts.push(x, y, w));
    const d = new Float32Array(pts.length / 3);
    for (let i = 0; i < d.length; i++) d[i] = grid.nearest(pts[3 * i], pts[3 * i + 1], FAR)?.[0] ?? FAR;
    const order = [...d.keys()].sort((i, j) => d[i] - d[j]);
    let acc = 0, worst = order[order.length - 1];
    for (const i of order) if ((acc += pts[3 * i + 2]) >= 0.95 * area) { worst = i; break; }
    const reach = d[worst];
    let bridge = false;
    if (reach < FAR) {
      const x = pts[3 * worst], y = pts[3 * worst + 1];
      const n = grid.nearest(x, y, FAR)!;
      const ux = (n[1] - x) / (n[0] || 1), uy = (n[2] - y) / (n[0] || 1);
      bridge = !!grid.nearest(x, y, Math.min(FAR, 4 * reach + 2), (px, py) => (px - x) * ux + (py - y) * uy < -0.5 * Math.hypot(px - x, py - y));
    }
    overhangs.push({ tris: Uint32Array.from(g), area, reach, bridge });
  }
  return { height, contact, floating, overhangs };
}
