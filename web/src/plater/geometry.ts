import type * as THREE from 'three';
import { T3, T3Utils, threeReady } from '../three-runtime';

import type { ConfigValue, PlateJson } from '../api/types';
import { toolValue } from '../options';
import type { Instance, PlateObject, Volume } from '../state/store';
import { fitProfile } from './layerProfile';
import { Nest, nestCell, nestShape, type NestItem, type NestResult, type NestShape } from './nest';
import { supportBvh, type Bvh } from './bvh';
import type { MeshData, MeshIn, MeshOut } from './mesh.worker';
import type { DisplayMesh } from './display-lod';
import type { ProjectItem, ProjectMaterials } from './threemf';
import { paintJson } from './paint';
import { LOADS, readLoads, sameSize, writeLoads, type P3, type StressLoads } from './stressLoads';


const DEG = Math.PI / 180;

let worker: Worker | null = null;
let nextRequest = 1;
const pending = new Map<number, (m: MeshOut) => void>();
const importedShells = new Map<string, THREE.BufferGeometry>();

export function request(msg: DistributiveOmit<MeshIn, 'id'>, on: (m: MeshOut) => void, transfer: Transferable[] = []) {
  if (!worker) {
    worker = new Worker(new URL('./mesh.worker.ts', import.meta.url), { type: 'module' });
    worker.onmessage = (e: MessageEvent<MeshOut>) => {
      if (e.data.type === 'shells') {
        const key = `${e.data.id}:${e.data.item ?? -1}`;
        const geo = importedShells.get(key);
        importedShells.delete(key);
        if (geo) { geo.userData.printInPlaceGap = e.data.gap; shellsChecked?.(geo); }
        return;
      }
      const h = pending.get(e.data.id);
      if (e.data.type === 'done' || e.data.type === 'error' || e.data.type === 'stats') pending.delete(e.data.id);
      h?.(e.data);
    };
    const fail = (message: string) => {
      worker?.terminate();
      worker = null;
      const all = [...pending];
      pending.clear();
      for (const [id, h] of all) h({ type: 'error', id, message });
    };
    worker.onerror = (e) => { e.preventDefault(); fail(e.message || 'Oops! Mesh processing worker stopped'); };
    worker.onmessageerror = () => fail('Oops! Couldn\'t process mesh data');
  }
  const id = nextRequest++;
  pending.set(id, on);
  worker.postMessage({ ...msg, id }, transfer);
}
type DistributiveOmit<T, K extends keyof T> = T extends unknown ? Omit<T, K> : never;

function toGeometry(d: MeshData & { id: number; item?: number }): THREE.BufferGeometry {
  const geo = new T3.BufferGeometry();
  geo.userData.sourceCentre = d.centre;
  geo.userData.contentSignature = d.contentSignature;
  geo.userData.simplification = d.simplification;
  geo.userData.meshStats = d.stats;
  geo.setAttribute('position', new T3.BufferAttribute(d.positions, 3));
  geo.setAttribute('normal', new T3.BufferAttribute(d.normals, 3));
  geo.setIndex(new T3.BufferAttribute(d.index, 1));
  geo.boundingBox = new T3.Box3(new T3.Vector3(...d.min), new T3.Vector3(...d.max));
  geo.boundingSphere = new T3.Sphere(geo.boundingBox.getCenter(new T3.Vector3()), d.radius);
  importedShells.set(`${d.id}:${d.item ?? -1}`, geo);
  if (d.display) setDisplay(geo, d.display);
  return geo;
}

export interface Drawn { display: THREE.BufferGeometry; motion?: THREE.BufferGeometry; edges?: THREE.BufferGeometry }
const drawnOf = new WeakMap<THREE.BufferGeometry, Drawn>();
export const drawn = (geo: THREE.BufferGeometry): Drawn | undefined => drawnOf.get(geo);
const pendingDisplay = new WeakSet<THREE.BufferGeometry>();

function displayGeometry(geo: THREE.BufferGeometry, arrays: DisplayMesh): THREE.BufferGeometry {
  const display = new T3.BufferGeometry();
  display.setAttribute('position', new T3.BufferAttribute(arrays.positions, 3));
  display.setAttribute('normal', new T3.BufferAttribute(arrays.normals, 3));
  display.setIndex(new T3.BufferAttribute(arrays.index, 1));
  if (!geo.boundingBox) geo.computeBoundingBox();
  if (!geo.boundingSphere) geo.computeBoundingSphere();
  display.boundingBox = geo.boundingBox;
  display.boundingSphere = geo.boundingSphere;
  return display;
}

function setMotion(geo: THREE.BufferGeometry, arrays: DisplayMesh) {
  const d = drawnOf.get(geo);
  if (d) d.motion = displayGeometry(geo, arrays);
}

function setDisplay(geo: THREE.BufferGeometry, arrays: DisplayMesh) {
  let edges: THREE.BufferGeometry | undefined;
  if (arrays.edges?.length) {
    edges = new T3.BufferGeometry();
    edges.setAttribute('position', new T3.BufferAttribute(arrays.edges, 3));
    if (!geo.boundingSphere) geo.computeBoundingSphere();
    edges.boundingSphere = geo.boundingSphere;
  }
  drawnOf.set(geo, { display: displayGeometry(geo, arrays), edges });
}

export function requestDisplay(geo: THREE.BufferGeometry, ready: () => void) {
  const position = geo.attributes.position;
  if (drawnOf.has(geo) || pendingDisplay.has(geo) || !position || position.itemSize !== 3) return;
  pendingDisplay.add(geo);
  const positions = Float32Array.from(position.array as ArrayLike<number>);
  const index = geo.index ? Uint32Array.from(geo.index.array as ArrayLike<number>) : null;
  request({ type: 'display', positions, index }, (m) => {
    if (m.type !== 'display') return;
    pendingDisplay.delete(geo);
    setDisplay(geo, m.display);
    ready();
  }, index ? [positions.buffer, index.buffer] : [positions.buffer]);
}

const paintShadingOf = new WeakMap<THREE.BufferGeometry, THREE.BufferGeometry | null>();
export function paintShading(geo: THREE.BufferGeometry, ready: () => void): THREE.BufferGeometry | undefined {
  const display = drawnOf.get(geo)?.display;
  if (display && geo.index && display.index?.count === geo.index.count) return display;
  if (paintShadingOf.has(geo)) return paintShadingOf.get(geo) ?? undefined;
  const position = geo.attributes.position;
  if (!position || position.itemSize !== 3) return undefined;
  paintShadingOf.set(geo, null);
  const positions = Float32Array.from(position.array as ArrayLike<number>);
  const index = geo.index ? Uint32Array.from(geo.index.array as ArrayLike<number>) : null;
  request({ type: 'display', positions, index }, (m) => {
    if (m.type !== 'display') return;
    paintShadingOf.set(geo, displayGeometry(geo, m.display));
    ready();
  }, index ? [positions.buffer, index.buffer] : [positions.buffer]);
  return undefined;
}
export function disposePaintShading(geo: THREE.BufferGeometry) {
  paintShadingOf.get(geo)?.dispose();
  paintShadingOf.delete(geo);
}

let shellsChecked: ((geo: THREE.BufferGeometry) => void) | null = null;
export const onShellsChecked = (f: (geo: THREE.BufferGeometry) => void) => void (shellsChecked = f);


function setBvh(geo: THREE.BufferGeometry, m: { bvh: Bvh; ms: number }) {
  geo.userData.bvh = m.bvh;
  geo.userData.bvhMs = m.ms;
}

export async function loadMesh(file: File, progress?: (pct: number) => void, simplify = false): Promise<THREE.BufferGeometry> {
  await threeReady;
  return new Promise((resolve, reject) => {
    let geo: THREE.BufferGeometry | null = null;
    request({ type: 'mesh', file, simplify }, (m) => {
      if (m.type === 'progress') progress?.(m.pct);
      else if (m.type === 'mesh') resolve((geo = toGeometry(m)));
      else if (m.type === 'motion' && geo) setMotion(geo, m.motion);
      else if (m.type === 'hull' && geo) geo.userData.hull = m.hull;
      else if (m.type === 'bvh' && geo) setBvh(geo, m);
      else if (m.type === 'error') reject(new Error(m.message));
    });
  });
}

export async function loadProject(file: File, on: {
  items(items: ProjectItem[], materials: ProjectMaterials): void;
  mesh(i: number, geometry: THREE.BufferGeometry, centre: THREE.Vector3): void;
  missing(i: number): void;
}, partsOnly = false): Promise<void> {
  await threeReady;
  return new Promise((resolve, reject) => {
    const geos = new Map<number, THREE.BufferGeometry>();
    request({ type: 'project', file, partsOnly }, (m) => {
      if (m.type === 'items') on.items(m.items, m.materials);
      else if (m.type === 'mesh') {
        const geo = toGeometry(m);
        geos.set(m.item!, geo);
        on.mesh(m.item!, geo, new T3.Vector3(...m.centre));
      } else if (m.type === 'motion') {
        const geo = geos.get(m.item!);
        if (geo) setMotion(geo, m.motion);
      } else if (m.type === 'hull') {
        const geo = geos.get(m.item!);
        if (geo) geo.userData.hull = m.hull;
      } else if (m.type === 'bvh') {
        const geo = geos.get(m.item!);
        if (geo) setBvh(geo, m);
      } else if (m.type === 'missing') on.missing(m.item);
      else if (m.type === 'done') resolve();
      else if (m.type === 'error') reject(new Error(m.message));
    });
  });
}

export function placeholderGeometry(size = 20): THREE.BufferGeometry {
  const geo = new T3.BoxGeometry(size, size, size).translate(0, 0, size / 2);
  geo.computeBoundingBox();
  geo.computeBoundingSphere();
  return geo;
}

function tiltScale(o: PlateObject): THREE.Matrix4 {
  const m = new T3.Matrix4().makeScale(...o.scale);
  m.premultiply(new T3.Matrix4().makeRotationX(o.rotX * DEG));
  m.premultiply(new T3.Matrix4().makeRotationY(o.rotY * DEG));
  return m;
}

function boxCorners(b: THREE.Box3): Float32Array {
  const out = new Float32Array(24);
  for (let i = 0; i < 8; i++) out.set([i & 1 ? b.max.x : b.min.x, i & 2 ? b.max.y : b.min.y, i & 4 ? b.max.z : b.min.z], 3 * i);
  return out;
}

const boxCache = new WeakMap<THREE.BufferGeometry, Map<string, THREE.Box3>>();
function transformedBox(geo: THREE.BufferGeometry, m: THREE.Matrix4, key: string): THREE.Box3 {
  let per = boxCache.get(geo);
  if (!per) boxCache.set(geo, (per = new Map()));
  let b = per.get(key);
  if (!b) {
    const e = m.elements;
    const axisAligned = [0, 4, 8].every((c) => [e[c], e[c + 1], e[c + 2]].filter((v) => Math.abs(v) > 1e-12).length === 1);
    const bvh = geo.userData.bvh as Bvh | undefined;
    if (!axisAligned && bvh && geo.index) {
      const p = geo.attributes.position.array, index = geo.index.array;
      const min = [], max = [];
      for (let k = 0; k < 3; ++k) {
        min.push(-supportBvh(bvh, p, index, -e[k], -e[k + 4], -e[k + 8]) + e[k + 12]);
        max.push(supportBvh(bvh, p, index, e[k], e[k + 4], e[k + 8]) + e[k + 12]);
      }
      b = new T3.Box3(new T3.Vector3(...min), new T3.Vector3(...max));
    } else {
      const p = (axisAligned && geo.boundingBox ? boxCorners(geo.boundingBox) : (geo.attributes.position.array as Float32Array));
      let x0 = Infinity, y0 = Infinity, z0 = Infinity, x1 = -Infinity, y1 = -Infinity, z1 = -Infinity;
      for (let i = 0; i < p.length; i += 3) {
        const x = p[i], y = p[i + 1], z = p[i + 2];
        const tx = e[0] * x + e[4] * y + e[8] * z + e[12], ty = e[1] * x + e[5] * y + e[9] * z + e[13], tz = e[2] * x + e[6] * y + e[10] * z + e[14];
        if (tx < x0) x0 = tx;
        if (tx > x1) x1 = tx;
        if (ty < y0) y0 = ty;
        if (ty > y1) y1 = ty;
        if (tz < z0) z0 = tz;
        if (tz > z1) z1 = tz;
      }
      b = new T3.Box3(new T3.Vector3(x0, y0, z0), new T3.Vector3(x1, y1, z1));
    }
    if (per.size > 64) per.clear();
    per.set(key, b);
  }
  return b;
}

export function objectMatrix(o: PlateObject): THREE.Matrix4 {
  const m = tiltScale(o);
  const b = transformedBox(o.geometry, m, `${o.rotX},${o.rotY},${o.scale}`);
  return m.premultiply(new T3.Matrix4().makeTranslation(-(b.min.x + b.max.x) / 2, -(b.min.y + b.max.y) / 2, -b.min.z));
}

export function topSlopes(o: PlateObject): { min: number; max: number } | null {
  const m = objectMatrix(o), pos = o.geometry.getAttribute('position'), index = o.geometry.getIndex();
  const a = new T3.Vector3(), b = new T3.Vector3(), c = new T3.Vector3();
  let min = Infinity, max = -Infinity;
  const count = index ? index.count : pos.count;
  for (let i = 0; i < count; i += 3) {
    const at = (k: number) => (index ? index.getX(i + k) : i + k);
    a.fromBufferAttribute(pos, at(0)).applyMatrix4(m); b.fromBufferAttribute(pos, at(1)).applyMatrix4(m); c.fromBufferAttribute(pos, at(2)).applyMatrix4(m);
    const n = c.sub(b).cross(a.sub(b)), area = n.length() / 2;
    if (area < 0.01 || n.z <= 0) continue;
    const slope = Math.acos(Math.min(1, n.z / (2 * area))) * 180 / Math.PI;
    if (slope >= 80) continue;
    min = Math.min(min, slope); max = Math.max(max, slope);
  }
  return min <= max ? { min, max } : null;
}

export function partBox(o: PlateObject, m = new T3.Matrix4()): THREE.Box3 {
  const box = transformedBox(o.geometry, m, `part:${m.elements.join()}`).clone();
  for (const v of o.volumes ?? []) {
    if (v.type !== 'part') continue;
    const at = m.clone().multiply(new T3.Matrix4().fromArray(v.matrix));
    box.union(transformedBox(v.geometry, at, `part:${at.elements.join()}`));
  }
  return box;
}

const partSize = (o: PlateObject) => partBox(o).getSize(new T3.Vector3()).toArray() as P3;

function moveLoads(l: StressLoads, from: THREE.Vector3, m: THREE.Matrix4, to: THREE.Vector3): StressLoads {
  const r3 = (v: THREE.Vector3) => v.toArray().map((x) => +x.toFixed(3)) as P3, scale = m.getMaxScaleOnAxis();
  const move = (r: StressLoads['anchors'][number]) => {
    const force = r.force && new T3.Vector3(...r.force), size = force?.length() ?? 0;
    return { points: r.points.map((p) => r3(new T3.Vector3(...p).add(from).applyMatrix4(m).sub(to))), radius: +(r.radius * scale).toFixed(3),
      ...(force ? { force: r3(force.transformDirection(m).multiplyScalar(size)) } : {}) };
  };
  return { anchors: l.anchors.map(move), loads: l.loads.map(move) };
}

export function objectLoads(o: PlateObject): StressLoads | null {
  const loads = readLoads(o.settings[LOADS]);
  return loads && (!loads.size || sameSize(loads.size, partSize(o))) ? loads : null;
}

export const storedLoads = (o: PlateObject, l: StressLoads) => writeLoads({ anchors: l.anchors, loads: l.loads, size: partSize(o).map((v) => +v.toFixed(3)) as P3, ...(l.preset ? { preset: l.preset } : {}) });

export function engineSettings(o: PlateObject, m: THREE.Matrix4): PlateObject['settings'] {
  if (o.settings[LOADS] === undefined) return o.settings;
  const loads = objectLoads(o);
  return { ...o.settings, [LOADS]: loads ? writeLoads(moveLoads(loads, partBox(o).min, m, partBox(o, m).min)) : '' };
}

export function importedLoads(o: PlateObject, value: ConfigValue, m: THREE.Matrix4): string {
  const loads = readLoads(value);
  return loads ? storedLoads(o, moveLoads(loads, partBox(o, m).min, m.clone().invert(), partBox(o).min)) : '';
}

export const earsJson = (o: PlateObject) => o.brimEars?.map(({ p, r }) => {
  const q = new T3.Vector3(...p).applyMatrix4(objectMatrix(o));
  return { x: +q.x.toFixed(4), y: +q.y.toFixed(4), z: +q.z.toFixed(4), radius: r };
});

export function instanceMatrix(o: PlateObject, inst: Instance): THREE.Matrix4 {
  const m = objectMatrix(o).premultiply(new T3.Matrix4().makeRotationZ(inst.rotZ * DEG));
  const b = transformedBox(o.geometry, m, `${o.rotX},${o.rotY},${o.scale},${inst.rotZ}`);
  return m.premultiply(new T3.Matrix4().makeTranslation(inst.x - (b.min.x + b.max.x) / 2, inst.y - (b.min.y + b.max.y) / 2, inst.z ?? 0));
}

export const objectHeight = (o: PlateObject) => { const b = instanceBox(o, o.instances[0]); return b.max.z - b.min.z; };

export function partMatrix(parent: Instance, geometry: THREE.BufferGeometry, centre: THREE.Vector3): { geometry: THREE.BufferGeometry; matrix: number[] } {
  const [mesh, back] = centred(geometry);
  geometry.dispose();
  return { geometry: mesh, matrix: new T3.Matrix4().makeTranslation(centre.x - parent.x, centre.y - parent.y, centre.z - (parent.z ?? 0)).multiply(back).elements };
}

export function instanceBox(o: PlateObject, inst: Instance): THREE.Box3 {
  const m = objectMatrix(o).premultiply(new T3.Matrix4().makeRotationZ(inst.rotZ * DEG));
  const b = transformedBox(o.geometry, m, `${o.rotX},${o.rotY},${o.scale},${inst.rotZ}`).clone();
  const c = new T3.Vector3((b.min.x + b.max.x) / 2, (b.min.y + b.max.y) / 2, 0);
  b.translate(new T3.Vector3(inst.x, inst.y, inst.z ?? 0).sub(c));
  for (const v of o.volumes ?? []) if (v.type === 'part') b.union(volumeBox(o, inst, v));
  return b;
}

export function volumeWorld(o: PlateObject, inst: Instance, v: Volume): THREE.Matrix4 {
  return instanceMatrix(o, inst).multiply(new T3.Matrix4().fromArray(v.matrix));
}

export function volumeBox(o: PlateObject, inst: Instance, v: Volume): THREE.Box3 {
  const m = volumeWorld(o, inst, v);
  return transformedBox(v.geometry, m, m.elements.join());
}

export function volumeGeometry(position: Float32Array, index: Uint32Array | Uint16Array | null, normal?: Float32Array): THREE.BufferGeometry {
  const geo = new T3.BufferGeometry();
  geo.setAttribute('position', new T3.BufferAttribute(position, 3));
  if (index) geo.setIndex(new T3.BufferAttribute(index, 1));
  if (normal) geo.setAttribute('normal', new T3.BufferAttribute(normal, 3));
  else geo.computeVertexNormals();
  geo.computeBoundingBox();
  const c = geo.boundingBox!.getCenter(new T3.Vector3());
  if (c.lengthSq() > 0) {
    geo.translate(-c.x, -c.y, -c.z);
    geo.computeBoundingBox();
  }
  geo.computeBoundingSphere();
  return geo;
}

export function primitiveGeometry(shape: 'Cube' | 'Cylinder' | 'Sphere' | 'Cone' | 'Disc' | 'Torus', side: number): THREE.BufferGeometry {
  const r = side / 2;
  const g = shape === 'Cube' ? new T3.BoxGeometry(side, side, side)
    : shape === 'Cylinder' ? new T3.CylinderGeometry(r, r, side, 120).rotateX(Math.PI / 2)
    : shape === 'Sphere' ? new T3.SphereGeometry(r, 90, 45).rotateX(Math.PI / 2)
    : shape === 'Cone' ? new T3.ConeGeometry(r, side, 120).rotateX(Math.PI / 2)
    : shape === 'Disc' ? new T3.CylinderGeometry(r, r, 0.2, 120).rotateX(Math.PI / 2)
    : new T3.TorusGeometry(r, side / 8, 60, 120);
  const welded = T3Utils.mergeVertices(new T3.BufferGeometry().setAttribute('position', g.getAttribute('position')).setIndex(g.index), 1e-4);
  g.dispose();
  return volumeGeometry(welded.attributes.position.array as Float32Array, welded.index!.array as Uint32Array);
}


export function bakeStl(o: PlateObject, matrix = objectMatrix(o)): Promise<Blob> {
  return bake(o.geometry, matrix);
}

function bakeVolume(o: PlateObject, v: Volume): Promise<Blob> {
  return bake(v.geometry, objectMatrix(o).multiply(new T3.Matrix4().fromArray(v.matrix)));
}

const baked = new WeakMap<THREE.BufferGeometry, Map<string, Promise<Blob>>>();
function bake(g: THREE.BufferGeometry, matrix: THREE.Matrix4): Promise<Blob> {
  const key = `${matrix.elements.join(',')}|${(g.attributes.position as THREE.BufferAttribute).version}|${g.index?.version ?? -1}`;
  const cache = baked.get(g) ?? new Map<string, Promise<Blob>>();
  baked.set(g, cache);
  const hit = cache.get(key);
  if (hit) return hit;
  const index = (g.index?.array as Uint32Array | Uint16Array | undefined) ?? null;
  const blob = new Promise<Blob>((resolve, reject) =>
    request({ type: 'bake', positions: g.attributes.position.array as Float32Array, index, matrix: matrix.elements }, (m) => {
      if (m.type === 'blob') resolve(m.blob);
      else if (m.type === 'error') reject(new Error(m.message));
    }),
  );
  if (cache.size >= 4) cache.delete(cache.keys().next().value!);
  cache.set(key, blob);
  blob.catch(() => cache.delete(key));
  return blob;
}

type NativePlate = (o: PlateObject, settings: (c: PlateObject['settings']) => Record<string, string>, profile: () => number[] | undefined, prefix: string) =>
  { entry: PlateJson['objects'][number]; files: { name: string; blob: () => Blob | Promise<Blob> }[] } | null;
let nativePlate: NativePlate | null = null, nativeFrame: ((o: PlateObject) => THREE.Matrix4 | null) | null = null;
export const setNativePlate = (f: NativePlate, frame: (o: PlateObject) => THREE.Matrix4 | null) => { nativePlate = f; nativeFrame = frame; };
export const engineFrame = (o: PlateObject) => o.native && nativeFrame?.(o) || objectMatrix(o);
const nativeFiles = new WeakMap<PlateJson['objects'][number], { name: string; blob: () => Blob | Promise<Blob> }[]>();

const tilted = (o: PlateObject) => o.rotX !== 0 || o.rotY !== 0 || o.scale.some((v) => v !== 1);

export function plateDescription(objects: PlateObject[], firstLayer = 0.2, unbaked: (o: PlateObject) => boolean = () => false): PlateJson {
  const used = new Set<string>();
  const plate: PlateJson = { objects: [] };
  for (const o of objects) {
    let file = `${o.name.replace(/[^A-Za-z0-9_.-]+/g, '_').replace(/\.(stl|obj)$/i, '')}.stl`;
    for (let k = 2; used.has(file); k++) file = file.replace(/(_\d+)?\.stl$/, `_${k}.stl`);
    used.add(file);
    const settings = (c: PlateObject['settings']) => Object.fromEntries(Object.entries(c).map(([k, v]) => [k, toolValue(k, v)]));
    const native = o.native && nativePlate?.(o, settings, () => o.layerProfile && fitProfile(o.layerProfile, objectHeight(o), firstLayer), file.replace(/\.stl$/, ''));
    if (native) {
      nativeFiles.set(native.entry, native.files);
      plate.objects.push(native.entry);
      continue;
    }
    const raw = tilted(o) && !o.volumes?.length && unbaked(o), paint = paintJson(o);
    const place = (i: Instance) => {
      if (!o.volumes?.some((v) => v.type === 'part')) return { x: i.x, y: i.y, z: i.z ?? 0 };
      const b = instanceBox(o, i);
      return { x: (b.min.x + b.max.x) / 2, y: (b.min.y + b.max.y) / 2, z: b.min.z };
    };
    plate.objects.push({
      ...(raw ? {} : { file }),
      name: o.name.replace(/\.(stl|obj)$/i, ''),
      extruder: o.extruder,
      instances: o.instances.map((i) => { const p = place(i); return { x: round(p.x), y: round(p.y), rot: round(i.rotZ), z: round(p.z), printable: i.printable !== false }; }),
      ...(Object.keys(o.settings).length ? { settings: settings(engineSettings(o, objectMatrix(o))) } : {}),
      ...(paint && !raw ? { paint } : {}),
      ...(o.brimEars?.length ? { brim_ears: earsJson(o) } : {}),
      ...(o.ranges?.length ? { ranges: o.ranges.map((r) => ({ z: [round(r.z[0]), round(r.z[1])], layer_height: r.layer_height, settings: settings(r.settings) })) } : {}),
      ...(o.layerProfile ? { layer_height_profile: fitProfile(o.layerProfile, objectHeight(o), firstLayer) } : {}),
      ...(o.volumes?.length ? { volumes: o.volumes.map((v, k) => ({
        file: file.replace(/\.stl$/, `.v${k + 1}.stl`),
        type: v.type,
        ...(v.type === 'seam' ? { seam_mode: v.seamMode ?? 'center' } : {}),
        name: v.name,
        ...(v.type === 'part' && paintJson(v) ? { paint: paintJson(v) } : {}),
        ...(v.extruder ? { extruder: v.extruder } : {}),
        ...(Object.keys(v.settings).length ? { settings: settings(v.settings) } : {}),
      })) } : {}),
      ...(raw ? { volumes: [{ file, type: 'part', name: file.replace(/\.stl$/, ''), transform: objectMatrix(o).transpose().toArray(), ...(paint ? { paint } : {}) }] } : {}),
    });
  }
  return plate;
}

export async function plateJson(objects: PlateObject[], firstLayer?: number, unbaked?: (o: PlateObject) => boolean): Promise<{ plate: PlateJson; files: { name: string; blob: Blob }[] }> {
  const plate = plateDescription(objects, firstLayer, unbaked);
  const files = new Map<string, Blob>();
  await Promise.all(plate.objects.map(async (entry, i) => {
    const own = nativeFiles.get(entry);
    if (own) return Promise.all(own.map(async (f) => files.set(f.name, await f.blob())));
    if (!entry.file) return void files.set(entry.volumes![0].file, await bakeStl(objects[i], new T3.Matrix4()));
    files.set(entry.file, await bakeStl(objects[i]));
    const vs = await Promise.all((objects[i].volumes ?? []).map((v) => bakeVolume(objects[i], v)));
    (entry.volumes ?? []).forEach((v, k) => files.set(v.file, vs[k]));
  }));
  return { plate, files: [...files].map(([name, blob]) => ({ name, blob })) };
}

export function meshSignature(o: PlateObject): unknown[] {
  return [o.geometry.userData.contentSignature ?? o.geometry.uuid, objectMatrix(o).elements, ...(o.volumes ?? []).map((v) => [meshSignature({ ...o, geometry: v.geometry, volumes: [] })[0], v.matrix])];
}

const round = (v: number) => Math.round(v * 1000) / 1000;

export function parsePoints(v: ConfigValue | undefined): THREE.Vector2[] {
  const list = Array.isArray(v) ? v.map(String) : typeof v === 'string' ? v.split(/[,;]/) : [];
  return list
    .map((s) => s.split('x').map(Number))
    .filter((p) => p.length === 2 && p.every(Number.isFinite))
    .map(([x, y]) => new T3.Vector2(x, y));
}

export function bedBounds(area: THREE.Vector2[]): { min: THREE.Vector2; max: THREE.Vector2; center: THREE.Vector2 } {
  const min = new T3.Vector2(Infinity, Infinity), max = new T3.Vector2(-Infinity, -Infinity);
  for (const p of area) {
    min.min(p);
    max.max(p);
  }
  if (!area.length) min.set(0, 0), max.set(200, 200);
  return { min, max, center: min.clone().add(max).multiplyScalar(0.5) };
}

const shapes = new WeakMap<THREE.BufferGeometry, Map<string, NestShape>>();

function shapeOf(o: PlateObject, rotZ: number, spacing: number, whole: boolean, { cell, W, H }: Nest): NestShape {
  const parts = (o.volumes ?? []).filter((v) => v.type === 'part');
  const key = parts.length ? '' : `${o.rotX},${o.rotY},${o.scale},${rotZ},${spacing},${cell},${Math.max(W, H)},${whole}`;
  let known = shapes.get(o.geometry);
  if (!known) shapes.set(o.geometry, known = new Map());
  const found = key && known.get(key);
  if (found) return found;
  const m = objectMatrix(o);
  const mesh = (g: THREE.BufferGeometry, matrix: THREE.Matrix4) => ({ position: g.attributes.position.array, index: g.index?.array ?? null, matrix: matrix.elements });
  const shape = nestShape([mesh(o.geometry, m), ...parts.map((v) => mesh(v.geometry, m.clone().multiply(new T3.Matrix4().fromArray(v.matrix))))], rotZ * DEG, spacing, cell, Math.max(W, H), whole);
  if (key) {
    if (known.size > 8) known.clear();
    known.set(key, shape);
  }
  return shape;
}

function nestOn(area: THREE.Vector2[], spacing: number, whole: boolean, turns: number[]) {
  const { min, max } = bedBounds(area), width = max.x - min.x, height = max.y - min.y, cell = nestCell(width, height);
  const square = area.length === 4 && area.every((p) => (p.x === min.x || p.x === max.x) && (p.y === min.y || p.y === max.y));
  const nest = new Nest({ width, height, outline: square ? null : area.map((p) => [p.x - min.x, p.y - min.y]) }, cell);
  const known = new Map<string, NestItem>();
  const item = (o: PlateObject, i: Instance): NestItem => {
    const key = `${o.id}:${i.rotZ}`;
    let found = known.get(key);
    if (!found) known.set(key, found = { id: known.size, poses: turns.map((turn) => shapeOf(o, i.rotZ + turn, spacing, whole, nest)) });
    return found;
  };
  const settle = (items: { i: Instance; item: NestItem }[], { spots, missed, box }: NestResult) => {
    const loose = !square || missed === items.length;
    const dx = loose ? 0 : (width - (box[0] + box[2]) * cell) / 2, dy = loose ? 0 : (height - (box[1] + box[3]) * cell) / 2;
    let x = max.x + spacing + 10, y = max.y, wide = 0;
    return new Map(items.map(({ i, item: { poses } }, k) => {
      const spot = spots[k], p = poses[spot?.pose ?? 0];
      if (!spot && y - p.height < min.y && y < max.y) { x += wide + spacing; y = max.y; wide = 0; }
      const left = spot ? Math.min(max.x - p.width, min.x + spot.x * cell + dx) : x, low = spot ? Math.min(max.y - p.height, min.y + spot.y * cell + dy) : y - p.height;
      if (!spot) { y = low - spacing; wide = Math.max(wide, p.width); }
      return [i.id, { x: left - p.x + p.cx, y: low - p.y + p.cy, rotZ: i.rotZ + turns[spot?.pose ?? 0] }];
    }));
  };
  return { nest, item, settle };
}

const placeAt = (o: PlateObject, at: Map<number, { x: number; y: number; rotZ: number }>): PlateObject => ({ ...o, instances: o.instances.map((i) => ({ ...i, ...at.get(i.id) })) });

function rowsOn(objects: PlateObject[], area: THREE.Vector2[], spacing: number): PlateObject[] {
  const { min, max, center } = bedBounds(area);
  const width = max.x - min.x;
  const items = objects.flatMap((o) =>
    o.instances.map((i) => {
      const b = instanceBox(o, i), s = b.getSize(new T3.Vector3()), c = b.getCenter(new T3.Vector3());
      return { o, i, w: s.x, d: s.y, dx: i.x - c.x, dy: i.y - c.y };
    }),
  );
  items.sort((a, b) => b.w * b.d - a.w * a.d);
  const rows: { items: typeof items; w: number; d: number }[] = [];
  for (const it of items) {
    const row = rows.find((r) => r.w + spacing + it.w <= width);
    if (row) {
      row.items.push(it);
      row.w += spacing + it.w;
      row.d = Math.max(row.d, it.d);
    } else rows.push({ items: [it], w: it.w, d: it.d });
  }
  const totalD = rows.reduce((n, r) => n + r.d, 0) + spacing * Math.max(0, rows.length - 1);
  const placed = new Map<number, { x: number; y: number }>();
  let y = center.y + totalD / 2;
  for (const r of rows) {
    let x = center.x - r.w / 2;
    for (const it of r.items) {
      placed.set(it.i.id, { x: x + it.w / 2 + it.dx, y: y - r.d / 2 + it.dy });
      x += it.w + spacing;
    }
    y -= r.d + spacing;
  }
  return objects.map((o) => ({ ...o, instances: o.instances.map((i) => ({ ...i, ...(placed.get(i.id) ?? {}) })) }));
}

const outsideCount = (objects: PlateObject[], area: THREE.Vector2[]) => outsideBed(objects, area, Infinity).size;

export function arrange(objects: PlateObject[], area: THREE.Vector2[], { spacing = 6, rotate = false, whole = false } = {}): PlateObject[] {
  const rows = rowsOn(objects, area, spacing);
  if (area.length < 3 || !outsideCount(rows, area)) return rows;
  const { nest, item, settle } = nestOn(area, spacing, whole, rotate ? [0, 90, 180, 270] : [0]);
  const items = objects.flatMap((o) => o.instances.map((i) => ({ i, item: item(o, i) })));
  const at = settle(items, nest.best(items.map((x) => x.item))), nested = objects.map((o) => placeAt(o, at));
  return outsideCount(nested, area) < outsideCount(rows, area) ? nested : rows;
}

export function fillWith(objects: PlateObject[], o: PlateObject, area: THREE.Vector2[], copy: () => Instance, { spacing = 6, whole = false, limit = 1000 } = {}): { objects: PlateObject[]; added: number } | null {
  if (area.length < 3) return null;
  const { nest, item, settle } = nestOn(area, spacing, whole, [0]);
  const size = ({ poses: [p] }: NestItem) => p.area;
  const kept = objects.flatMap((ob) => ob.instances.map((i) => ({ i, item: item(ob, i), own: ob.id === o.id }))).sort((a, b) => Number(a.own) - Number(b.own) || size(b.item) - size(a.item));
  const room = Math.min(limit, Math.ceil(nest.W * nest.H * nest.cell ** 2 / size(kept[kept.length - 1].item)));
  const extra = Array.from({ length: room }, copy), like = item(o, extra[0]);
  const inRows = (n: number) => rowsOn(objects.map((ob) => (ob.id === o.id ? { ...ob, instances: [...ob.instances, ...extra.slice(0, n)] } : ob)), area, spacing);
  let lo = -1, hi = room + 1;
  while (hi - lo > 1) {
    const mid = (lo + hi) >> 1;
    if (!outsideCount(inRows(mid), area)) lo = mid; else hi = mid;
  }
  const items = [...kept, ...extra.map((i) => ({ i, item: like, own: true }))], order = items.map((_, k) => k);
  let best: NestResult | null = null, count = -1;
  for (const mode of [0, 1]) {
    const found = nest.pack(items.map((x) => x.item), order, mode, false), placed = found.spots.filter(Boolean).length;
    if (placed > count) { best = { ...found, missed: 0 }; count = placed; }
  }
  const added = count - kept.length;
  if (lo >= 0 && lo >= added) return { added: lo, objects: inRows(lo) };
  if (!best || added < 0) return null;
  const at = settle(items.slice(0, count), best);
  return { added, objects: objects.map((ob) => placeAt(ob.id === o.id ? { ...ob, instances: [...ob.instances, ...extra.slice(0, added)] } : ob, at)) };
}

export function freeSpots(objects: PlateObject[], o: PlateObject, area: THREE.Vector2[], count: number): { x: number; y: number }[] {
  const { min, max } = bedBounds(area);
  const [at] = o.instances, own = instanceBox(o, at), size = own.getSize(new T3.Vector3()), c = own.getCenter(new T3.Vector3());
  const hx = size.x / 2, hy = size.y / 2, gap = 3, step = Math.max(2, Math.min(size.x, size.y) / 8);
  const boxes = objects.flatMap((ob) => ob.instances.map((i) => instanceBox(ob, i)));
  const spots: { x: number; y: number }[] = [];
  for (let y = max.y - hy - 2; y >= min.y + hy && spots.length < count; y -= step)
    for (let x = min.x + hx + 2; x <= max.x - hx && spots.length < count;) {
      const hit = boxes.find((b) => x + hx + gap > b.min.x && x - hx - gap < b.max.x && y + hy + gap > b.min.y && y - hy - gap < b.max.y);
      if (hit) { x = Math.max(x + 1e-3, hit.max.x + hx + gap); continue; }
      const box = new T3.Box3(new T3.Vector3(x - hx, y - hy, 0), new T3.Vector3(x + hx, y + hy, 0));
      if (area.length > 2 && !boxInArea(box, area)) { x += step; continue; }
      spots.push({ x: x + at.x - c.x, y: y + at.y - c.y });
      boxes.push(box);
    }
  return spots;
}

export const nextFreeSpot = (objects: PlateObject[], o: PlateObject, area: THREE.Vector2[]): { x: number; y: number } | null => freeSpots(objects, o, area, 1)[0] ?? null;

export function nearestFreeSpot(objects: PlateObject[], size: THREE.Vector2, from: THREE.Vector2, area: THREE.Vector2[]): THREE.Vector2 | null {
  const { min, max } = bedBounds(area);
  const boxes = objects.flatMap((ob) => ob.instances.map((i) => instanceBox(ob, i)));
  const step = Math.max(2, Math.min(size.x, size.y) / 4);
  const hx = size.x / 2 + 1, hy = size.y / 2 + 1;
  let best: THREE.Vector2 | null = null, far = Infinity;
  for (let y = min.y + hy; y <= max.y - hy; y += step)
    for (let x = min.x + hx; x <= max.x - hx; x += step) {
      const d = Math.hypot(x - from.x, y - from.y);
      if (d >= far || boxes.some((b) => x + hx >= b.min.x && x - hx <= b.max.x && y + hy >= b.min.y && y - hy <= b.max.y)) continue;
      if (area.length > 2 && !boxInArea(new T3.Box3(new T3.Vector3(x - hx + 1, y - hy + 1, 0), new T3.Vector3(x + hx - 1, y + hy - 1, 0)), area)) continue;
      best = new T3.Vector2(x, y);
      far = d;
    }
  return best;
}

function edgeDistance(a: THREE.Vector2, b: THREE.Vector2, x: number, y: number): number {
  const dx = b.x - a.x, dy = b.y - a.y;
  const t = Math.max(0, Math.min(1, ((x - a.x) * dx + (y - a.y) * dy) / (dx * dx + dy * dy || 1)));
  return Math.hypot(x - a.x - t * dx, y - a.y - t * dy);
}

function inPolygon(poly: THREE.Vector2[], x: number, y: number): boolean {
  let c = false;
  for (let i = 0, j = poly.length - 1; i < poly.length; j = i++) {
    const a = poly[i], b = poly[j];
    if (edgeDistance(a, b, x, y) <= 1e-3) return true;
    if (a.y > y !== b.y > y && x < ((b.x - a.x) * (y - a.y)) / (b.y - a.y) + a.x) c = !c;
  }
  return c;
}

export function boxInArea(b: THREE.Box3, area: THREE.Vector2[]): boolean {
  return [[b.min.x, b.min.y], [b.max.x, b.min.y], [b.max.x, b.max.y], [b.min.x, b.max.y]].every(([x, y]) => inPolygon(area, x, y));
}

function hullInArea(o: PlateObject, inst: Instance, area: THREE.Vector2[]): boolean {
  const pieces = [{ geometry: o.geometry, at: instanceMatrix(o, inst) }, ...(o.volumes ?? []).filter((v) => v.type === 'part').map((v) => ({ geometry: v.geometry, at: volumeWorld(o, inst, v) }))];
  const p = new T3.Vector3();
  return pieces.every(({ geometry, at }) => {
    const all = geometry.attributes.position, points = (geometry.userData.hull as Float32Array | undefined) ?? (all.count <= 200_000 ? all.array : []);
    for (let i = 0; i < points.length; i += 3) if (p.fromArray(points, i).applyMatrix4(at) && !inPolygon(area, p.x, p.y)) return false;
    return true;
  });
}

const convex = (area: THREE.Vector2[]) => {
  const turns = area.map((a, i) => { const b = area[(i + 1) % area.length], c = area[(i + 2) % area.length]; return (b.x - a.x) * (c.y - b.y) - (b.y - a.y) * (c.x - b.x); });
  return turns.every((t) => t >= -1e-6) || turns.every((t) => t <= 1e-6);
};

export function outsideBed(objects: PlateObject[], area: THREE.Vector2[], height: number): Set<number> {
  const out = new Set<number>();
  for (const o of objects)
    for (const i of o.instances) {
      if (i.printable === false) continue;
      const b = instanceBox(o, i);
      if (b.max.z > height + 1e-3 || (!boxInArea(b, area) && !(area.length > 4 && convex(area) && hullInArea(o, i, area)))) out.add(i.id);
    }
  return out;
}

export function centred(g: THREE.BufferGeometry): [THREE.BufferGeometry, THREE.Matrix4] {
  const copy = g.clone();
  copy.computeBoundingBox();
  const c = copy.boundingBox!.getCenter(new T3.Vector3());
  copy.translate(-c.x, -c.y, -c.z);
  copy.computeBoundingBox();
  copy.computeBoundingSphere();
  return [copy, new T3.Matrix4().makeTranslation(c.x, c.y, c.z)];
}
