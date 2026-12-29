import * as THREE from 'three';
import { OPTIONS } from '../options';
import { effectiveConfig, getState, setState, toast, updateObject, type Instance, type PlateObject, type State } from '../state/store';
import { instanceMatrix, objectLoads, storedLoads } from './geometry';
import { stressObject } from './stressOverlay';
import { ADAPTIVE_SOURCE, LOADS, type LoadCase, type P3, type StressLoads } from './stressLoads';
import { loadCase } from './loadCases';
import { faceAt, markFace, type StressPart } from './stressRegions';

export type MarkKind = 'anchors' | 'loads';
export interface MarkRef { kind: MarkKind; index: number }
export interface LoadsUi { kind: MarkKind; picked: MarkRef | null; turning: P3 | null }

const START_FORCE = 10;
let ui: LoadsUi = { kind: 'anchors', picked: null, turning: null };
const listeners = new Set<() => void>();
export const loadsUi = () => ui;
export const subscribeLoadsUi = (l: () => void) => (listeners.add(l), () => void listeners.delete(l));
export function setLoadsUi(patch: Partial<LoadsUi>) {
  ui = { ...ui, ...patch };
  listeners.forEach((l) => l());
}

const none = (): StressLoads => ({ anchors: [], loads: [] });
export const loadsOf = (o: PlateObject): StressLoads => objectLoads(o) ?? none();

export const marksUsed = (o: PlateObject) => String(o.settings[ADAPTIVE_SOURCE] ?? effectiveConfig(getState(), 'process')[ADAPTIVE_SOURCE] ?? 'auto') === 'loads';

export function loadsTarget(s: State = getState()): { o: PlateObject; inst: Instance } | null {
  const o = s.selected && !s.selected.all ? s.objects.find((x) => x.id === s.selected!.object) : undefined;
  const inst = o?.instances.find((i) => i.id === s.selected?.instance) ?? o?.instances[0];
  return o && inst && !o.project ? { o, inst } : null;
}

export function openLoads() {
  const o = stressObject(getState());
  if (getState().gizmo === 'loads') return setState({ gizmo: 'none' });
  if (!OPTIONS[LOADS] || !o || o.project) return;
  const selected = getState().selected;
  setLoadsUi({ kind: loadsOf(o).anchors.length && !loadsOf(o).loads.length ? 'loads' : 'anchors', picked: null, turning: null });
  setState({ gizmo: 'loads', ...(selected?.object === o.id && selected.volume === undefined && selected.range === undefined ? {} : { selected: { object: o.id, instance: o.instances[0].id } }) });
}

export function setObjectValues(o: PlateObject, values: Record<string, string>, name: string) {
  const process = effectiveConfig(getState(), 'process'), settings = { ...o.settings };
  for (const [key, value] of Object.entries(values)) {
    if (value === String(process[key] ?? '')) delete settings[key];
    else settings[key] = value;
  }
  updateObject(o.id, { settings }, name);
}

function put(o: PlateObject, next: StressLoads, name: string) {
  setObjectValues(o, { [LOADS]: storedLoads(o, next), [ADAPTIVE_SOURCE]: 'loads' }, name);
}

export function applyLoadCase(o: PlateObject, inst: Instance, kind: 'auto' | 'custom' | LoadCase) {
  setLoadsUi({ picked: null, turning: null });
  if (kind === 'auto') return setObjectValues(o, { [ADAPTIVE_SOURCE]: 'auto' }, 'Change load');
  if (kind === 'custom') return put(o, { ...loadsOf(o), preset: undefined }, 'Change load');
  const marks = loadCase(o, inst, kind, START_FORCE);
  if (!marks) return void toast('operations_failed', { detail: 'This part has no flat face to hold. Mark the faces by hand.' });
  put(o, marks, 'Change load');
  setLoadsUi({ kind: 'loads', picked: { kind: 'loads', index: 0 } });
}

const along = (force: THREE.Vector3, m: THREE.Matrix4) => { const size = force.length(); return force.clone().transformDirection(m).multiplyScalar(size); };
const tidy = (v: THREE.Vector3) => v.toArray().map((x) => +x.toFixed(3)) as P3;
export const worldForce = (o: PlateObject, inst: Instance, force: P3) => along(new THREE.Vector3(...force), instanceMatrix(o, inst));
export const partForce = (o: PlateObject, inst: Instance, force: THREE.Vector3) => tidy(along(force, instanceMatrix(o, inst).invert()));

export function addMark(o: PlateObject, inst: Instance, part: StressPart, tri: number) {
  const face = faceAt(part.geometry, tri), all = loadsOf(o), kind = ui.kind;
  if (!face) return;
  const push = face.normal.length() > 0.3 ? face.normal.clone().transformDirection(part.matrix).normalize().multiplyScalar(-START_FORCE)
    : along(new THREE.Vector3(0, 0, -START_FORCE), instanceMatrix(o, inst).invert());
  const mark = markFace(o, part, tri, kind === 'loads' ? tidy(push) : undefined);
  if (!mark) return;
  put(o, { ...all, preset: undefined, [kind]: [...all[kind], mark] }, kind === 'loads' ? 'Add load' : 'Add fixed face');
  setLoadsUi({ picked: { kind, index: all[kind].length } });
}

export function pickMark(o: PlateObject, at: MarkRef) {
  if (!marksUsed(o)) setObjectValues(o, { [ADAPTIVE_SOURCE]: 'loads' }, 'Change load');
  setLoadsUi({ kind: at.kind, picked: at });
}

export function removeMark(o: PlateObject, at: MarkRef) {
  const all = loadsOf(o);
  put(o, { ...all, preset: undefined, [at.kind]: all[at.kind].filter((_, i) => i !== at.index) }, at.kind === 'loads' ? 'Remove load' : 'Remove fixed face');
  setLoadsUi({ picked: null, turning: null });
}

export function clearMarks(o: PlateObject) {
  put(o, none(), 'Remove all loads');
  setLoadsUi({ picked: null, turning: null });
}

export function setForce(o: PlateObject, inst: Instance, index: number, force: THREE.Vector3) {
  if (force.length() < 1e-3) return;
  const all = loadsOf(o);
  put(o, { ...all, loads: all.loads.map((r, i) => (i === index ? { ...r, force: partForce(o, inst, force) } : r)) }, 'Change load');
}

export function removePicked(): boolean {
  const target = loadsTarget();
  if (!target || !ui.picked) return false;
  removeMark(target.o, ui.picked);
  return true;
}
