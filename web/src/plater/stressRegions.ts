import * as THREE from 'three';
import type { PlateObject } from '../state/store';
import { partBox } from './geometry';
import { faceNormal, facesAround } from './measure';
import { triangleCount } from './paint';
import type { P3, StressRegion } from './stressLoads';

type V = THREE.Vector3;
export interface StressPart { volume?: number; geometry: THREE.BufferGeometry; matrix: THREE.Matrix4 }
export interface StressFace { tris: Set<number>; area: number; centre: V; normal: V; drawn: THREE.BufferGeometry }
export interface MarkedFace { part: StressPart; face: StressFace }

const FLAT = Math.cos(0.6 * Math.PI / 180), SMOOTH = Math.cos(25 * Math.PI / 180), FACING = Math.cos(60 * Math.PI / 180);
const ALIKE = 4, WHOLE = 0.4, MANY = 400, POINTS = 240;

export const stressParts = (o: PlateObject): StressPart[] => [{ geometry: o.geometry, matrix: new THREE.Matrix4() },
  ...(o.volumes ?? []).filter((v) => v.type === 'part').map((v) => ({ volume: v.id, geometry: v.geometry, matrix: new THREE.Matrix4().fromArray(v.matrix) }))];

const corner = (g: THREE.BufferGeometry, t: number, k: number, out: V) => out.fromBufferAttribute(g.attributes.position, g.index ? g.index.getX(3 * t + k) : 3 * t + k);
const A = new THREE.Vector3(), B = new THREE.Vector3(), C = new THREE.Vector3(), U = new THREE.Vector3();
function areaOf(g: THREE.BufferGeometry, t: number): number {
  corner(g, t, 0, A); corner(g, t, 1, B); corner(g, t, 2, C);
  return B.sub(A).cross(C.sub(A)).length() / 2;
}
const middle = (g: THREE.BufferGeometry, t: number) => corner(g, t, 0, new THREE.Vector3()).add(corner(g, t, 1, B)).add(corner(g, t, 2, C)).divideScalar(3);

const totals = new WeakMap<THREE.BufferGeometry, number>();
function totalArea(g: THREE.BufferGeometry): number {
  let sum = totals.get(g);
  if (sum === undefined) {
    sum = 0;
    for (let t = 0, n = triangleCount(g); t < n; t++) sum += areaOf(g, t);
    totals.set(g, sum);
  }
  return sum;
}

function trianglesAround(g: THREE.BufferGeometry, seed: number): number[] {
  const p = g.attributes.position.array, index = g.index!.array, patches = new Map<number, number>();
  const flat = (from: number) => {
    const normal = faceNormal(p, index, from, new THREE.Vector3());
    const tris = facesAround(g, from, (next) => next.dot(normal) > FLAT), area = tris.reduce((sum, t) => sum + areaOf(g, t), 0);
    for (const t of tris) if (!patches.has(t)) patches.set(t, area);
    return { tris, area };
  };
  const base = flat(seed);
  let count = 1;
  const smooth = facesAround(g, seed, (next, from, t) => {
    if (next.dot(from) <= SMOOTH) return false;
    let area = patches.get(t);
    if (area === undefined) { area = flat(t).area; count++; }
    return area < ALIKE * base.area && base.area < ALIKE * area;
  });
  if (smooth.length <= base.tris.length) return base.tris;
  if (count < MANY || smooth.reduce((sum, t) => sum + areaOf(g, t), 0) < WHOLE * totalArea(g)) return smooth;
  if (!g.boundingBox) g.computeBoundingBox();
  const at = middle(g, seed), reach = 0.06 * g.boundingBox!.getSize(U).length(), facing = faceNormal(p, index, seed, new THREE.Vector3());
  return facesAround(g, seed, (next, _, t) => next.dot(facing) > FACING && middle(g, t).distanceTo(at) < reach);
}

const faces = new WeakMap<THREE.BufferGeometry, Map<number, StressFace>>();
export function faceAt(g: THREE.BufferGeometry, seed: number): StressFace | null {
  if (!g.index) return null;
  let known = faces.get(g);
  if (!known) faces.set(g, (known = new Map()));
  const hit = known.get(seed);
  if (hit) return hit;
  const tris = trianglesAround(g, seed), positions = new Float32Array(9 * tris.length), centre = new THREE.Vector3(), normal = new THREE.Vector3(), n = new THREE.Vector3();
  let area = 0;
  tris.forEach((t, i) => {
    for (let k = 0; k < 3; k++) corner(g, t, k, A).toArray(positions, 9 * i + 3 * k);
    const size = areaOf(g, t);
    area += size;
    centre.addScaledVector(middle(g, t), size);
    normal.addScaledVector(faceNormal(g.attributes.position.array, g.index!.array, t, n), size);
  });
  const drawn = new THREE.BufferGeometry().setAttribute('position', new THREE.BufferAttribute(positions, 3));
  const face = { tris: new Set(tris), area, centre: centre.divideScalar(area || 1), normal: normal.divideScalar(area || 1), drawn };
  for (const t of tris) known.set(t, face);
  return face;
}

function spread(g: THREE.BufferGeometry, face: StressFace, matrix: THREE.Matrix4): { points: V[]; step: number } {
  for (let step = Math.max(0.6, Math.sqrt(face.area / 200)); ; step *= 1.15) {
    const cells = new Map<string, V>();
    for (const t of face.tris) {
      const a = corner(g, t, 0, new THREE.Vector3()), b = corner(g, t, 1, new THREE.Vector3()).sub(a), c = corner(g, t, 2, new THREE.Vector3()).sub(a);
      const n = Math.min(400, Math.max(1, Math.ceil(Math.max(b.length(), c.length(), b.distanceTo(c)) / step)));
      for (let i = 0; i < n && cells.size <= POINTS; i++) for (let j = 0; j < n - i; j++) {
        const q = a.clone().addScaledVector(b, (i + 1 / 3) / n).addScaledVector(c, (j + 1 / 3) / n), key = `${Math.floor(q.x / step)},${Math.floor(q.y / step)},${Math.floor(q.z / step)}`;
        if (!cells.has(key)) cells.set(key, q);
      }
      if (cells.size > POINTS) break;
    }
    if (cells.size <= POINTS) return { points: [...cells.values()].map((p) => p.applyMatrix4(matrix)), step };
  }
}

const fixed = (v: V): P3 => v.toArray().map((x) => +x.toFixed(2)) as P3;
export function markFace(o: PlateObject, part: StressPart, tri: number, force?: P3): StressRegion | null {
  const face = faceAt(part.geometry, tri);
  if (!face) return null;
  const from = partBox(o).min, { points, step } = spread(part.geometry, face, part.matrix), seed = middle(part.geometry, tri).applyMatrix4(part.matrix);
  return { points: [seed, ...points].map((p) => fixed(p.sub(from))), radius: +Math.min(1.5, Math.max(0.5, 0.75 * step)).toFixed(2), ...(force ? { force } : {}) };
}

const marked = new Map<string, MarkedFace | null>();
export function markedFace(o: PlateObject, r: StressRegion): MarkedFace | null {
  const parts = stressParts(o), key = [...parts.map((p) => `${p.geometry.uuid}@${p.matrix.elements.join()}`), r.radius, r.points.length, ...r.points.slice(0, 4), r.points.at(-1)].join('|');
  const known = marked.get(key);
  if (known !== undefined) return known;
  const seed = new THREE.Vector3(...r.points[0]).add(partBox(o).min), at = new THREE.Vector3(), near = new THREE.Vector3(), triangle = new THREE.Triangle();
  let best: { part: StressPart; tri: number; distance: number } | null = null;
  for (const part of parts) {
    at.copy(seed).applyMatrix4(part.matrix.clone().invert());
    for (let t = 0, n = triangleCount(part.geometry); t < n; t++) {
      corner(part.geometry, t, 0, triangle.a); corner(part.geometry, t, 1, triangle.b); corner(part.geometry, t, 2, triangle.c);
      const distance = triangle.closestPointToPoint(at, near).distanceTo(at);
      if (!best || distance < best.distance) best = { part, tri: t, distance };
    }
  }
  const face = best && best.distance < 0.1 ? faceAt(best.part.geometry, best.tri) : null, again = face && markFace(o, best!.part, best!.tri);
  const same = again && again.points.length === r.points.length && [Math.min(1, r.points.length - 1), r.points.length - 1].every((k) =>
    again.points[k].every((v, a) => Math.abs(v - r.points[k][a]) < 0.05));
  const out = face && same ? { part: best!.part, face } : null;
  if (marked.size > 256) marked.clear();
  marked.set(key, out);
  return out;
}
