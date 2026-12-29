import type { PreviewData } from './data';
import { MoveType } from './format';

export interface VisibleLine { z: number; move: number; change: number }
export interface VisibleLines { change: Float32Array; worst: VisibleLine[] }

const OUTER_WALL = 2, OVERHANG_WALL = 3;
const STEP = 0.5, REACH = 0.6;
const VISIBLE = 0.3, MIN_LENGTH = 5, MIN_SHARE = 0.25, WORST = 6;

class WallSamples {
  private x = new Float32Array(1024);
  private y = new Float32Array(1024);
  private flow = new Float32Array(1024);
  private next = new Int32Array(1024);
  private head = new Int32Array(1024).fill(-1);
  count = 0;

  clear(expected: number) {
    const size = 1 << Math.max(10, Math.ceil(Math.log2(expected + 1)));
    if (this.x.length < size) {
      this.x = new Float32Array(size);
      this.y = new Float32Array(size);
      this.flow = new Float32Array(size);
      this.next = new Int32Array(size);
      this.head = new Int32Array(size);
    }
    this.head.fill(-1);
    this.count = 0;
  }

  private slot(cx: number, cy: number) {
    return (Math.imul(cx, 73856093) ^ Math.imul(cy, 19349663)) & (this.head.length - 1);
  }

  add(x: number, y: number, flow: number) {
    const i = this.count++, s = this.slot(Math.floor(x / REACH), Math.floor(y / REACH));
    this.x[i] = x;
    this.y[i] = y;
    this.flow[i] = flow;
    this.next[i] = this.head[s];
    this.head[s] = i;
  }

  nearest(x: number, y: number) {
    const cx = Math.floor(x / REACH), cy = Math.floor(y / REACH);
    let best = REACH * REACH, flow = 0;
    for (let dx = -1; dx <= 1; ++dx)
      for (let dy = -1; dy <= 1; ++dy)
        for (let i = this.head[this.slot(cx + dx, cy + dy)]; i >= 0; i = this.next[i]) {
          const d = (this.x[i] - x) ** 2 + (this.y[i] - y) ** 2;
          if (d < best) { best = d; flow = this.flow[i]; }
        }
    return flow;
  }
}

export function findVisibleLines(d: PreviewData): VisibleLines {
  const change = new Float32Array(d.loaded).fill(NaN);
  let below = new WallSamples(), here = new WallSamples();
  const found: (VisibleLine & { layer: number; score: number })[] = [];
  const length = (i: number) => Math.hypot(d.pos[i * 4] - d.pos[i * 4 - 4], d.pos[i * 4 + 1] - d.pos[i * 4 - 3]);
  const isWall = (i: number) => (d.type[i] & 0x7f) === MoveType.Extrude && (d.role[i] === OUTER_WALL || d.role[i] === OVERHANG_WALL);
  for (let k = 0; k < d.layers.length; ++k) {
    const first = Math.max(1, d.layers[k].first), end = d.layerEnd[k];
    let samples = 0;
    for (let i = first; i < end; ++i) if (isWall(i)) samples += Math.max(1, Math.ceil(length(i) / STEP));
    here.clear(samples);
    let wall = 0, changed = 0, score = 0;
    for (let i = first; i < end; ++i) {
      const flow = d.mm3[i] * d.feed[i];
      if (!isWall(i) || !(flow > 0)) continue;
      const x = d.pos[i * 4 - 4], y = d.pos[i * 4 - 3], len = length(i), n = Math.max(1, Math.ceil(len / STEP));
      const sx = (d.pos[i * 4] - x) / n, sy = (d.pos[i * 4 + 1] - y) / n;
      wall += len;
      let most = NaN;
      for (let s = 0; s < n; ++s) {
        const px = x + sx * (s + 0.5), py = y + sy * (s + 0.5);
        here.add(px, py, flow);
        const old = k > 1 ? below.nearest(px, py) : 0;
        if (!old) continue;
        const c = Math.max(flow / old, old / flow) - 1;
        if (!(c <= most)) most = c;
        if (c >= VISIBLE) { changed += len / n; score += (len / n) * Math.log(1 + c); }
      }
      change[i] = most;
    }
    if (changed >= Math.max(MIN_LENGTH, MIN_SHARE * wall)) found.push({ layer: k, z: d.layers[k].z, move: end - 1, change: Math.exp(score / changed) - 1, score });
    [below, here] = [here, below];
  }
  const worst: typeof found = [];
  for (const f of found) {
    const last = worst[worst.length - 1];
    if (!last || f.layer > last.layer + 2) worst.push(f);
    else if (f.score > last.score) worst[worst.length - 1] = f;
  }
  return { change, worst: worst.sort((a, b) => b.score - a.score).slice(0, WORST).sort((a, b) => b.z - a.z) };
}
