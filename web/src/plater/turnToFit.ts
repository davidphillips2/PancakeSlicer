import type * as THREE from 'three';
import type { PlateObject } from '../state/store';
import { bedBounds, instanceBox, instanceMatrix, volumeWorld } from './geometry';

const TURN = 180;

export function turnToFit(o: PlateObject, area: THREE.Vector2[], height: number, blocked: THREE.Vector2[] = []): number | null {
  const i = o.instances[0], box = instanceBox(o, i), { min, max } = bedBounds(area);
  const long = Math.hypot(box.max.x - box.min.x, box.max.y - box.min.y);
  if (box.max.z - box.min.z > height || long / Math.SQRT2 > Math.max(max.x - min.x, max.y - min.y)) return null;
  const cos = Array.from({ length: 2 * TURN }, (_, k) => Math.cos(k * Math.PI / TURN)), sin = cos.map((_, k) => Math.sin(k * Math.PI / TURN));
  const reach = new Float64Array(2 * TURN).fill(-Infinity);
  const parts = [{ g: o.geometry, m: instanceMatrix(o, i) }, ...(o.volumes ?? []).filter((v) => v.type === 'part').map((v) => ({ g: v.geometry, m: volumeWorld(o, i, v) }))];
  for (const { g, m: { elements: e } } of parts) {
    const p = (g.userData.hull ?? g.attributes.position.array) as Float32Array;
    for (let v = 0; v < p.length; v += 3) {
      const x = e[0] * p[v] + e[4] * p[v + 1] + e[8] * p[v + 2] + e[12] - i.x, y = e[1] * p[v] + e[5] * p[v + 1] + e[9] * p[v + 2] + e[13] - i.y;
      for (let k = 0; k < TURN; k++) {
        const d = x * cos[k] + y * sin[k];
        if (d > reach[k]) reach[k] = d;
        if (-d > reach[k + TURN]) reach[k + TURN] = -d;
      }
    }
  }
  const at = (k: number) => { const j = ((Math.round(k * 1e6) / 1e6) % 360 + 360) % 360; return Math.max(reach[Math.floor(j)], reach[Math.ceil(j) % 360]); };
  const ccw = Math.sign(area.reduce((n, a, k) => { const b = area[(k + 1) % area.length]; return n + a.x * b.y - b.x * a.y; }, 0));
  const edges = area.flatMap((a, k) => { const b = area[(k + 1) % area.length], l = ccw * Math.hypot(b.x - a.x, b.y - a.y), nx = (b.y - a.y) / l, ny = (a.x - b.x) / l;
    return l ? { nx, ny, d: a.x * nx + a.y * ny, k: Math.atan2(ny, nx) * TURN / Math.PI } : []; });
  let best: number | null = null, room = 0.05;
  for (let turn = 0; turn < TURN; turn++) {
    const cx = (min.x + max.x + at(TURN - turn) - at(-turn)) / 2, cy = (min.y + max.y + at(270 - turn) - at(90 - turn)) / 2;
    const slack = Math.min(...edges.map((e) => e.d - cx * e.nx - cy * e.ny - at(e.k - turn)));
    if (slack <= room || blocked.length && !cos.some((_, k) => blocked.every((b) => (b.x - cx) * cos[k] + (b.y - cy) * sin[k] > at(k - turn)))) continue;
    if (!turn) return null;
    best = turn; room = slack;
  }
  return best;
}
