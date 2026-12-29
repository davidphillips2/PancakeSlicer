import * as THREE from 'three';
import { undoable } from '../state/history';
import { effectiveConfig, getState, newId, printerPreset, setState, toast, VOLUME_ORDER, type PlateObject, type Volume } from '../state/store';
import { centred, instanceBox, instanceMatrix, volumeWorld } from './geometry';

const TOUCH = 0.3, BRIDGE = 1.5, EDGE = 0.5, WIDE = 0.6;

interface Piece { geometry: THREE.BufferGeometry; world: THREE.Matrix4 }
type Turn = 'none' | 'x' | 'y';

export function stackTurn(pieces: Piece[], box: THREE.Box3): Turn | null {
  const size = box.getSize(new THREE.Vector3()), cell = Math.max(0.2, Math.max(size.x, size.y) / 500), pad = Math.ceil(BRIDGE / cell) + 1;
  const w = Math.ceil(size.x / cell) + 2 * pad, h = Math.ceil(size.y / cell) + 2 * pad, left = box.min.x - pad * cell, front = box.min.y - pad * cell;
  const map = () => new Uint8Array(w * h), bottom = map(), top = map(), ceiling = map(), v = [0, 1, 2].map(() => new THREE.Vector3());
  for (const { geometry, world } of pieces) {
    const pos = geometry.getAttribute('position'), index = geometry.getIndex(), count = index ? index.count : pos.count;
    for (let i = 0; i < count; i += 3) {
      v.forEach((p, k) => p.fromBufferAttribute(pos, index ? index.getX(i + k) : i + k).applyMatrix4(world));
      const [a, b, c] = v, ux = b.x - a.x, uy = b.y - a.y, uz = b.z - a.z, vx = c.x - a.x, vy = c.y - a.y, vz = c.z - a.z;
      const nz = ux * vy - uy * vx, low = Math.min(a.z, b.z, c.z), high = Math.max(a.z, b.z, c.z);
      if (Math.abs(nz) < 1e-9) continue;
      const flat = nz > 0.75 * Math.hypot(uy * vz - uz * vy, uz * vx - ux * vz, nz);
      const marks = nz < 0 ? low < box.min.z + TOUCH && bottom : high > box.max.z - TOUCH ? top : flat && ceiling;
      if (!marks) continue;
      const x0 = Math.floor((Math.min(a.x, b.x, c.x) - left) / cell), x1 = Math.floor((Math.max(a.x, b.x, c.x) - left) / cell);
      const y0 = Math.floor((Math.min(a.y, b.y, c.y) - front) / cell), y1 = Math.floor((Math.max(a.y, b.y, c.y) - front) / cell);
      for (let y = y0; y <= y1; y++)
        for (let x = x0; x <= x1; x++) {
          const px = left + (x + 0.5) * cell - a.x, py = front + (y + 0.5) * cell - a.y;
          const s = (px * vy - py * vx) / nz, t = (ux * py - uy * px) / nz, z = a.z + s * uz + t * vz;
          if (s < -1e-6 || t < -1e-6 || s + t > 1 + 1e-6) continue;
          if (marks === ceiling || (marks === top ? z > box.max.z - TOUCH : z < box.min.z + TOUCH)) marks[y * w + x] = 1;
        }
    }
  }
  const mirrored = (m: Uint8Array, turn: Turn) => m.map((_, i) => { const x = i % w, y = (i - x) / w; return turn === 'x' ? m[(h - 1 - y) * w + x] : m[y * w + w - 1 - x]; });
  const grown = (m: Uint8Array, by: number) => {
    const r = Math.round(by / cell), across = map(), out = map();
    for (let y = 0; y < h; y++) for (let x = 0, last = -Infinity; x < w + r; x++) {
      if (x < w && m[y * w + x]) last = x;
      if (x >= r && last >= x - 2 * r) across[y * w + x - r] = 1;
    }
    for (let x = 0; x < w; x++) for (let y = 0, last = -Infinity; y < h + r; y++) {
      if (y < h && across[y * w + x]) last = y;
      if (y >= r && last >= y - 2 * r) out[(y - r) * w + x] = 1;
    }
    return out;
  };
  const shrunk = (m: Uint8Array, by: number) => grown(m.map((on) => 1 - on), by).map((on) => 1 - on);
  const rests = (upper: Uint8Array, lower: Uint8Array) => {
    const bridged = shrunk(grown(lower, BRIDGE), BRIDGE), edge = grown(lower, EDGE);
    let hanging = 0, x0 = w, x1 = 0, y0 = h, y1 = 0;
    upper.forEach((on, i) => {
      if (!on) return;
      if (!bridged[i] && !edge[i]) return void hanging++;
      const x = i % w, y = (i - x) / w;
      x0 = Math.min(x0, x), x1 = Math.max(x1, x), y0 = Math.min(y0, y), y1 = Math.max(y1, y);
    });
    return hanging * cell * cell <= 1 && (x1 - x0) * cell >= WIDE * size.x - cell && (y1 - y0) * cell >= WIDE * size.y - cell;
  };
  if (rests(bottom, top)) return 'none';
  if (shrunk(ceiling, BRIDGE).includes(1)) return null;
  return (['x', 'y'] as const).find((turn) => rests(mirrored(top, turn), top) && rests(bottom, mirrored(bottom, turn))) ?? null;
}

const number = (v: unknown) => Number([v].flat()[0]) || 0;

function measured(id: number) {
  const s = getState(), o = s.objects.find((x) => x.id === id);
  if (!o) return null;
  const inst = o.instances[0], box = instanceBox(o, inst), process = { ...effectiveConfig(s, 'process'), ...o.settings };
  const gap = Math.max(0.2, number(process.support_top_z_distance)), height = box.max.z - box.min.z;
  const pieces = [{ geometry: o.geometry, world: instanceMatrix(o, inst) },
    ...(o.volumes ?? []).filter((v) => v.type === 'part').map((v) => ({ geometry: v.geometry, world: volumeWorld(o, inst, v) }))];
  return { o, inst, box, process, gap, height, step: height + gap, turn: stackTurn(pieces, box), name: o.name.replace(/\.(stl|obj)$/i, '') };
}

export function stackRoom(id: number): number {
  const m = measured(id), room = number(printerPreset(getState())?.config.printable_height) || Infinity;
  return m ? Math.min(100, Math.floor((room + m.gap) / m.step)) : 0;
}

export function openStack(id: number) {
  const m = measured(id);
  if (!m) return;
  if (!m.turn) return toast('cant_stack', { name: m.name });
  if (stackRoom(id) < 2) return toast('no_room_to_stack', { name: m.name });
  setState({ selected: { object: id, instance: m.inst.id }, appDialog: 'stack' });
}

export function stackCopies(id: number, count: number, iron: boolean) {
  const m = measured(id);
  if (!m?.turn) return;
  const { o, inst, box, process, gap, height, step, turn, name } = m;
  const into = instanceMatrix(o, inst), back = into.clone().invert(), centre = box.getCenter(new THREE.Vector3());
  const [mesh, offset] = centred(o.geometry);
  const own: Volume = { id: 0, name, type: 'part', geometry: mesh, matrix: offset.elements, extruder: 0, settings: {}, paint: o.paint };
  const copies = Array.from({ length: count - 1 }, (_, i) => i + 1).flatMap((k) => {
    const place = new THREE.Matrix4().makeTranslation(centre.x, centre.y, centre.z + k * step);
    if (turn !== 'none' && k % 2) place.multiply(turn === 'x' ? new THREE.Matrix4().makeRotationX(Math.PI) : new THREE.Matrix4().makeRotationY(Math.PI));
    place.multiply(new THREE.Matrix4().makeTranslation(-centre.x, -centre.y, -centre.z));
    const move = back.clone().multiply(place).multiply(into);
    return [own, ...(o.volumes ?? [])].map((v): Volume => ({ ...v, id: newId(), native: undefined, text: undefined, svg: undefined, name: `${v.name} ${k + 1}`,
      matrix: move.clone().multiply(new THREE.Matrix4().fromArray(v.matrix)).elements }));
  });
  const ranges = o.ranges?.flatMap((r) => Array.from({ length: count }, (_, k) => {
    const [lo, hi] = turn !== 'none' && k % 2 ? [height - r.z[1], height - r.z[0]] : r.z;
    return { ...r, id: k ? newId() : r.id, z: [lo + k * step, hi + k * step] as [number, number] };
  }));
  const source = new File([o.source], o.source.name.replace(/(\.[^.]+)?$/, ` x${count}$1`), { type: o.source.type });
  const next: PlateObject = { ...o, source, ranges, layerProfile: undefined, settings: iron && process.ironing_type !== 'solid' ? { ...o.settings, ironing_type: 'top' } : o.settings,
    volumes: [...(o.volumes ?? []), ...copies].sort((a, b) => VOLUME_ORDER.indexOf(a.type) - VOLUME_ORDER.indexOf(b.type)) };
  undoable('Stack copies', () => setState((st) => ({ objects: st.objects.map((x) => x.id === id ? next : x),
    selected: { object: id, instance: inst.id, allInstances: true } })));
  toast('stacked', { count, gap: +gap.toFixed(2), turned: turn !== 'none' });
}
