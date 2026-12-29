import * as THREE from 'three';
import { useSyncExternalStore } from 'react';
import type { PlateObject, State } from '../state/store';
import { effectiveConfig, getState, subscribeStore } from '../state/store';
import { canPreviewStress, followsStress, inspectStress, readsStressFile, stressAnswer, stressQuery, subscribeAnswers, type StressField, type StressQuery } from '../stress';

const TENSION = new THREE.Color('#d9534f'), COMPRESSION = new THREE.Color('#2a9d8f'), UNLOADED = new THREE.Color('#8a8f98');
const LOADED_LENGTH = 0.9, UNLOADED_LENGTH = 0.4;

export type StressView = 'stress' | 'infill' | 'walls';
let shown = true, view: StressView | null = null, readers = 0;
let target: { id: number; query: StressQuery } | null = null;
let current: { field: StressField; loaded: THREE.BufferGeometry; unloaded: THREE.BufferGeometry } | null = null;
let timer: ReturnType<typeof setTimeout> | undefined;
let seen: unknown[] = [];
const listeners = new Set<() => void>();
const emit = () => listeners.forEach((l) => l());

const loadedLine = new THREE.LineBasicMaterial({ vertexColors: true, transparent: true, depthWrite: false });
const unloadedLine = new THREE.LineBasicMaterial({ color: UNLOADED, transparent: true, opacity: 0.35, depthWrite: false });

export const stressShown = () => shown;
export const useStressShown = () => useSyncExternalStore(subscribeStress, stressShown);
export function setStressShown(on: boolean) {
  if (on === shown) return;
  shown = on;
  refresh();
  emit();
}
export const stressView = () => view;
export const useStressView = () => useSyncExternalStore(subscribeStress, stressView);
export function setStressView(next: StressView | null) {
  if (next !== view) { view = next; emit(); }
  if (next) setStressShown(true);
}

export function subscribeStress(listener: () => void) {
  listeners.add(listener);
  if (readers++ === 0) { stops = [subscribeStore(() => { if (changed()) refresh(); }), subscribeAnswers(refresh)]; changed(); refresh(); }
  return () => {
    listeners.delete(listener);
    if (--readers > 0) return;
    stops.forEach((stop) => stop());
    stops = [];
    clearTimeout(timer);
    drop();
    target = null;
  };
}
let stops: (() => void)[] = [];

function changed(): boolean {
  const s = getState(), next = [s.objects, s.selected, s.dirty, s.resolved, s.projectPresets, s.process, s.printer, s.tab, s.records, s.gizmo];
  if (next.every((v, i) => v === seen[i])) return false;
  seen = next;
  return true;
}

export function stressObject(s: State): PlateObject | null {
  const picked = s.selected && !s.selected.all ? s.objects.find((o) => o.id === s.selected!.object) : undefined;
  return picked ?? (s.objects.length === 1 ? s.objects[0] : null);
}

function wanted(s: State): typeof target {
  if (!shown || s.tab !== 'prepare' || !['none', 'move', 'rotate', 'scale'].includes(s.gizmo)) return null;
  const o = stressObject(s);
  if (!o || o.project?.placeholder || !(followsStress(s)(o) || !canPreviewStress() && readsStressFile(s)(o))) return null;
  const query = stressQuery({ ...effectiveConfig(s, 'process'), ...o.settings });
  return query && { id: o.id, query };
}

function drop() {
  current?.loaded.dispose();
  current?.unloaded.dispose();
  current = null;
}

function refresh() {
  const next = wanted(getState()), answer = stressAnswer(next?.query ?? null);
  const moved = next?.id !== target?.id || next?.query.sha256 !== target?.query.sha256;
  target = next;
  clearTimeout(timer);
  if (next && !answer) timer = setTimeout(() => void inspectStress(next.query), 300);
  const field = answer?.field ?? (moved || !next || answer?.error ? undefined : current?.field);
  const redraw = field !== current?.field;
  if (redraw) {
    drop();
    if (field) current = { field, ...segments(field) };
  }
  if (moved || redraw || !next) emit();
}

function segments({ vectors, bbox }: StressField) {
  const { pos, dir, cls, voxel } = vectors;
  const spacing = Math.max(voxel, Math.cbrt(bbox.size[0] * bbox.size[1] * bbox.size[2] / Math.max(1, cls.length)));
  const loaded: number[] = [], colors: number[] = [], unloaded: number[] = [];
  for (let i = 0; i < cls.length; ++i) {
    const half = spacing * (cls[i] ? LOADED_LENGTH : UNLOADED_LENGTH) / 2, out = cls[i] ? loaded : unloaded;
    for (const side of [-half, half]) out.push(pos[3 * i] + side * dir[3 * i], pos[3 * i + 1] + side * dir[3 * i + 1], pos[3 * i + 2] + side * dir[3 * i + 2]);
    const c = cls[i] === 1 ? TENSION : COMPRESSION;
    if (cls[i]) colors.push(c.r, c.g, c.b, c.r, c.g, c.b);
  }
  const geometry = (points: number[]) => new THREE.BufferGeometry().setAttribute('position', new THREE.Float32BufferAttribute(points, 3));
  return { loaded: geometry(loaded).setAttribute('color', new THREE.Float32BufferAttribute(colors, 3)), unloaded: geometry(unloaded) };
}

export function localBox(o: PlateObject): THREE.Box3 {
  const box = (g: THREE.BufferGeometry) => { if (!g.boundingBox) g.computeBoundingBox(); return g.boundingBox!; };
  const out = box(o.geometry).clone();
  for (const v of o.volumes ?? []) if (v.type === 'part') out.union(box(v.geometry).clone().applyMatrix4(new THREE.Matrix4().fromArray(v.matrix)));
  return out;
}

export function stressFits(field: StressField, o: PlateObject): boolean {
  const size = localBox(o).getSize(new THREE.Vector3()).toArray();
  return size.every((v, k) => Math.abs(v - field.bbox.size[k]) <= Math.max(0.5, 0.02 * v));
}

export const stressTarget = () => (target && current ? target : null);

export function stressLines(o: PlateObject, placed: THREE.Matrix4): THREE.LineSegments[] {
  if (!current) return [];
  const shift = localBox(o).min.sub(new THREE.Vector3(...current.field.bbox.min));
  const matrix = placed.clone().multiply(new THREE.Matrix4().makeTranslation(shift));
  return [new THREE.LineSegments(current.unloaded, unloadedLine), new THREE.LineSegments(current.loaded, loadedLine)].map((line) => {
    line.matrixAutoUpdate = false;
    line.matrix.copy(matrix);
    line.renderOrder = 3;
    line.raycast = () => {};
    return line;
  });
}
