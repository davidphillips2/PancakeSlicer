import * as THREE from 'three';
import { beginBusy } from '../state/busy';
import { undoable } from '../state/history';
import { effectiveConfig, getState, newId, setState, toast, type PlateObject, type State, type TextSpec, type Volume } from '../state/store';
import { displayLabel } from '../components/fields/labels';
import { OPTIONS } from '../options';
import { display } from '../profiles/format';
import { firstLayer } from '../slice-input';
import { objectMatrix } from './geometry';
import { objectLabels, plainName } from './object-names';
import { TEXT_DEFAULT, textMesh } from './text';

const EDGE = 1.5, LARGEST = 6, SMALLEST = 5, STEP = 0.5, FLAT = 0.02, GAP = 1.2, CAPITAL = 0.75, LETTER = 0.62;
const TURNS = [0, 90, 45, 135, 15, 75, 105, 165, 30, 60, 120, 150];

interface Under { z: number; flat: number[]; cut: number[] }
interface Spot { size: number; x: number; y: number; angle: number; pick: number }

const labels = (o: PlateObject) => (o.volumes ?? []).filter((v) => v.type === 'negative' && v.text && v.text.depth < 0.6
  && objectMatrix(o).multiply(new THREE.Matrix4().fromArray(v.matrix)).elements[10] < 0);

function underside(o: PlateObject, volumes: Volume[], depth: number): Under {
  const base = objectMatrix(o), p = new THREE.Vector3();
  const points = (geometry: THREE.BufferGeometry, m: THREE.Matrix4) => {
    const pos = geometry.getAttribute('position'), index = geometry.index, n = index ? index.count : pos.count, out = new Float32Array(n * 3);
    for (let i = 0; i < n; i++) p.fromBufferAttribute(pos, index ? index.getX(i) : i).applyMatrix4(m).toArray(out, i * 3);
    return out;
  };
  const place = (v: Volume) => points(v.geometry, base.clone().multiply(new THREE.Matrix4().fromArray(v.matrix)));
  const solid = [points(o.geometry, base), ...volumes.filter((v) => v.type === 'part').map(place)];
  let z = Infinity;
  for (const t of solid) for (let i = 2; i < t.length; i += 3) if (t[i] < z) z = t[i];
  const under: Under = { z, flat: [], cut: [] };
  for (const t of solid) for (let i = 0; i < t.length; i += 9)
    if (Math.max(t[i + 2], t[i + 5], t[i + 8]) < z + FLAT) under.flat.push(t[i], t[i + 1], t[i + 3], t[i + 4], t[i + 6], t[i + 7]);
  for (const t of volumes.filter((v) => v.type === 'negative').map(place)) for (let i = 0; i < t.length; i += 9)
    if (Math.min(t[i + 2], t[i + 5], t[i + 8]) < z + depth) under.cut.push(t[i], t[i + 1], t[i + 3], t[i + 4], t[i + 6], t[i + 7]);
  return under;
}

function squareTo(t: number[]): number {
  let best = 0, least = Infinity;
  for (let angle = 0; angle < 90; angle++) {
    const c = Math.cos(angle * Math.PI / 180), s = Math.sin(angle * Math.PI / 180);
    let x0 = Infinity, y0 = Infinity, x1 = -Infinity, y1 = -Infinity;
    for (let i = 0; i < t.length; i += 2) {
      const x = t[i] * c + t[i + 1] * s, y = t[i + 1] * c - t[i] * s;
      if (x < x0) x0 = x; if (x > x1) x1 = x; if (y < y0) y0 = y; if (y > y1) y1 = y;
    }
    const area = (x1 - x0) * (y1 - y0);
    if (area < least * 0.99) { least = area; best = angle; }
  }
  return best;
}

function roomiest(under: Under, shapes: { w: number; h: number }[], unit: number): Spot | null {
  let best: Spot | null = null;
  const square = squareTo(under.flat);
  for (const turned of TURNS) {
    const angle = square + turned;
    const c = Math.cos(angle * Math.PI / 180), s = Math.sin(angle * Math.PI / 180);
    const turn = (t: number[]) => { const out = new Float64Array(t.length); for (let i = 0; i < t.length; i += 2) { out[i] = t[i] * c + t[i + 1] * s; out[i + 1] = t[i + 1] * c - t[i] * s; } return out; };
    const flat = turn(under.flat);
    let x0 = Infinity, y0 = Infinity, x1 = -Infinity, y1 = -Infinity;
    for (let i = 0; i < flat.length; i += 2) { x0 = Math.min(x0, flat[i]); x1 = Math.max(x1, flat[i]); y0 = Math.min(y0, flat[i + 1]); y1 = Math.max(y1, flat[i + 1]); }
    const cell = Math.max(0.25, (x1 - x0) / 400, (y1 - y0) / 400), nx = Math.ceil((x1 - x0) / cell), ny = Math.ceil((y1 - y0) / cell);
    if (!(nx > 0 && ny > 0)) return null;
    const full = new Uint8Array(nx * ny);
    const fill = (t: Float64Array, value: number) => {
      for (let i = 0; i < t.length; i += 6) {
        const ys = [t[i + 1], t[i + 3], t[i + 5]], from = Math.max(0, Math.ceil((Math.min(...ys) - y0) / cell - 0.5)), to = Math.min(ny - 1, Math.floor((Math.max(...ys) - y0) / cell - 0.5));
        for (let r = from; r <= to; r++) {
          const y = y0 + (r + 0.5) * cell;
          let a = Infinity, b = -Infinity;
          for (let e = 0; e < 3; e++) {
            const ax = t[i + e * 2], ay = t[i + e * 2 + 1], bx = t[i + (e * 2 + 2) % 6], by = t[i + (e * 2 + 3) % 6];
            if ((ay <= y) === (by <= y)) continue;
            const x = ax + (y - ay) / (by - ay) * (bx - ax);
            a = Math.min(a, x); b = Math.max(b, x);
          }
          const left = Math.max(0, Math.ceil((a - x0) / cell - 0.5)), right = Math.min(nx - 1, Math.floor((b - x0) / cell - 0.5));
          if (left <= right) full.fill(value, r * nx + left, r * nx + right + 1);
        }
      }
    };
    fill(flat, 1);
    fill(turn(under.cut), 0);
    const sum = new Int32Array((nx + 1) * (ny + 1));
    for (let r = 0; r < ny; r++) for (let q = 0, row = 0; q < nx; q++) { row += full[r * nx + q]; sum[(r + 1) * (nx + 1) + q + 1] = sum[r * (nx + 1) + q + 1] + row; }
    shapes.forEach(({ w, h }, pick) => {
      for (let step = LARGEST; step >= SMALLEST && step * unit > (best?.size ?? 0); step -= STEP) {
        const size = step * unit;
        const bw = Math.ceil((w * size + 2 * EDGE * unit) / cell), bh = Math.ceil((h * size + 2 * EDGE * unit) / cell);
        let near = Infinity, at: [number, number] | null = null;
        for (let r = 0; r + bh <= ny; r++) for (let q = 0; q + bw <= nx; q++) {
          const a = r * (nx + 1) + q, b = a + bh * (nx + 1);
          if (sum[b + bw] - sum[b] - sum[a + bw] + sum[a] < bw * bh) continue;
          const d = Math.hypot(q + bw / 2 - nx / 2, r + bh / 2 - ny / 2);
          if (d < near) { near = d; at = [x0 + (q + bw / 2) * cell, y0 + (r + bh / 2) * cell]; }
        }
        if (at) { best = { size, x: at[0] * c - at[1] * s, y: at[0] * s + at[1] * c, angle, pick }; break; }
      }
    });
    if (best && (best as Spot).size === LARGEST * unit) break;
  }
  return best;
}

function namesFor(s: State, o: PlateObject): string[] {
  const name = plainName(o.name), twins = s.objects.filter((x) => plainName(x.name) === name), base = effectiveConfig(s, 'process');
  const value = (x: PlateObject, k: string) => display(k, x.settings[k] ?? base[k]);
  const differ = [...new Set(twins.flatMap((x) => Object.keys(x.settings)))].filter((k) => twins.some((x) => value(x, k) !== value(o, k)));
  const values = !differ.length || differ.length > 3 ? [] : [
    [name, ...differ.map((k) => `${displayLabel(k, OPTIONS[k]?.label ?? k)} ${value(o, k)}`)].join(' '),
    [name, ...differ.map((k) => value(o, k))].join(' '),
  ];
  return [...values, objectLabels(s.objects).get(o.id)!];
}

function layouts(name: string): string[] {
  const words = name.toUpperCase().split(/[\s_]+/).filter(Boolean), out = new Set<string>();
  const longest = Math.max(...words.map((w) => w.length));
  for (let width = words.join(' ').length; width >= longest; width--) {
    const lines: string[] = [];
    for (const w of words) if (lines.length && `${lines[lines.length - 1]} ${w}`.length <= width) lines[lines.length - 1] += ` ${w}`; else lines.push(w);
    out.add(lines.join('\n'));
  }
  return [...out];
}

async function label(o: PlateObject, under: Under, name: string, depth: number, unit: number): Promise<Volume | null> {
  const texts = layouts(name);
  const guess = roomiest(under, texts.map((t) => { const lines = t.split('\n'); return { w: LETTER * Math.max(...lines.map((l) => l.length)), h: CAPITAL + GAP * (lines.length - 1) }; }), unit);
  if (!guess) return null;
  const { centred } = await textMesh({ ...TEXT_DEFAULT, text: texts[guess.pick], size: 10, depth });
  const box = centred.boundingBox!.getSize(new THREE.Vector3());
  const spot = roomiest(under, [{ w: box.x / 10, h: box.y / 10 }], unit);
  if (!spot) return null;
  const spec: TextSpec = { ...TEXT_DEFAULT, text: texts[guess.pick], size: spot.size, depth };
  centred.scale(spot.size / 10, spot.size / 10, 1);
  centred.computeBoundingBox();
  centred.computeBoundingSphere();
  const matrix = objectMatrix(o).invert().multiply(new THREE.Matrix4().makeTranslation(spot.x, spot.y, under.z + depth / 2))
    .multiply(new THREE.Matrix4().makeRotationZ(spot.angle * Math.PI / 180)).multiply(new THREE.Matrix4().makeRotationX(Math.PI)).elements;
  return { id: newId(), name: spec.text.replace(/\n/g, ' '), type: 'negative', geometry: centred, matrix, extruder: 0, settings: {}, text: spec };
}

export async function writeNames(ids: number[]) {
  const s = getState(), objects = s.objects.filter((o) => ids.includes(o.id)), depth = firstLayer(s), unit = Math.sqrt((parseFloat(String(effectiveConfig(s, 'machine').nozzle_diameter)) || 0.4) / 0.4);
  const busy = beginBusy('Writing names'), made = new Map<number, Volume>(), full: string[] = [];
  try {
    for (const o of objects) {
      const old = labels(o), under = underside(o, (o.volumes ?? []).filter((v) => !old.includes(v)), depth), names = namesFor(s, o);
      let v: Volume | null = null;
      for (const name of names) if ((v = await label(o, under, name, depth, unit))) break;
      if (v) made.set(o.id, v); else full.push(names[names.length - 1]);
    }
  } catch (e) {
    toast('text', { detail: e instanceof Error ? e.message : String(e) });
  } finally {
    busy.end();
  }
  if (made.size) undoable('Write name underneath', () => setState((st) => ({ objects: st.objects.map((o) => {
    const v = made.get(o.id), old = v && labels(o);
    return v ? { ...o, volumes: [...(o.volumes ?? []).filter((x) => !old!.includes(x)), v] } : o;
  }) })));
  if (full.length) toast('no_room_for_name', { names: full.join(', ') });
}
