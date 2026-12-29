import { objectValues } from '../profiles/view';
import * as THREE from 'three';
import { arrangeAll, bedArea, turnOntoBed, turnsToFit } from '../actions';
import type { Config } from '../api/types';
import { instanceBox, objectMatrix, outsideBed } from '../plater/geometry';
import { nozzleLabel, outOfReach } from '../plater/nozzleReach';
import { scaleToBuildVolume } from '../plater/objectOps';
import { largestPlane, layOnFace, layOnFacePlanes, linearOf } from '../plater/transforms';
import { undoable } from '../state/history';
import { getState, setState, subscribeStore, type PlateObject, type State } from '../state/store';
import { selectionValues } from '../profiles/view';
import type { PreflightIn, PreflightOut } from './preflight.worker';
import { threeReady } from '../three-runtime';

export type IssueKind = 'bed' | 'floating' | 'reach' | 'overhang' | 'contact' | 'footprint';
export interface Issue {
  key: string;
  objectId: number;
  name: string;
  kind: IssueKind;
  title?: string;
  tris: Uint32Array;
  pose: string;
  fix?: { label: string; run(): void };
}

const REACH_MM = 6, REGION_MM2 = 10, POINT_CONTACT_MM2 = 5, SMALL_FOOT_MM2 = 50, TALL_MM = 10, AUTO_SUPPORT_MM2 = 30;

const on = (v: unknown) => v === true || v === 1 || v === '1' || v === 'true';
const num = (v: unknown, d: number) => { const n = parseFloat(String(Array.isArray(v) ? v[0] : v)); return Number.isFinite(n) ? n : d; };

const firstLayer = (cfg: Config) => num(cfg.initial_layer_print_height, 0.2);

let worker: Worker | null = null;
let seq = 0;
const waiting = new Map<number, { resolve(o: PreflightOut): void; reject(e: Error): void; key: string }>();
const cache = new Map<string, Promise<PreflightOut>>();
function mesh(o: PlateObject) {
  const pieces = [{ geometry: o.geometry, at: null }, ...parts(o).map((v) => ({ geometry: v.geometry, at: new THREE.Matrix4().fromArray(v.matrix) }))];
  const count = (g: THREE.BufferGeometry) => g.attributes.position.count;
  const positions = new Float32Array(3 * pieces.reduce((n, p) => n + count(p.geometry), 0));
  const index = new Uint32Array(pieces.reduce((n, p) => n + (p.geometry.index?.count ?? count(p.geometry)), 0));
  const v = new THREE.Vector3();
  let vertices = 0, corners = 0;
  for (const { geometry, at } of pieces) {
    const pos = geometry.attributes.position, of = geometry.index?.array, n = of?.length ?? pos.count;
    if (at) for (let i = 0; i < pos.count; i++) v.fromBufferAttribute(pos, i).applyMatrix4(at).toArray(positions, 3 * (vertices + i));
    else positions.set(pos.array, 3 * vertices);
    if (of && !vertices) index.set(of, corners);
    else for (let i = 0; i < n; i++) index[corners + i] = vertices + (of ? of[i] : i);
    vertices += pos.count, corners += n;
  }
  return { positions, index };
}

const flag = (v: unknown) => on(Array.isArray(v) ? v[0] : v);
const mode = (cfg: Config) => String(Array.isArray(cfg.nonplanar_mode) ? cfg.nonplanar_mode[0] : cfg.nonplanar_mode ?? 'off');
const poseOf = (o: PlateObject) => [o, ...parts(o)].map((x) => x.geometry.uuid).join() + objectMatrix(o).elements.map((e) => e.toFixed(4)).join();
const parts = (o: PlateObject) => (o.volumes ?? []).filter((v) => v.type === 'part');

function analysis(o: PlateObject, cfg: Config, nozzle: number): Promise<PreflightOut> {
  const layer = num(cfg.layer_height, 0.2), slope = (Math.atan(layer / nozzle) * 180) / Math.PI;
  const threshold = Math.min(num(cfg.support_threshold_angle, 30) || 30, slope), waves = (cfg.wave_overhangs === undefined || flag(cfg.wave_overhangs)) && mode(cfg) !== 'smooth_morph' || mode(cfg) === 'slant';
  const m = objectMatrix(o).elements;
  const key = `${poseOf(o)}:${parts(o).map((v) => v.matrix.join()).join()}:${firstLayer(cfg)}:${threshold}:${waves}`;
  let p = cache.get(key);
  if (p) return p;
  const fail = (e: Event) => {
    const error = new Error(e instanceof ErrorEvent && e.message ? e.message : 'Oops! The background model checker stopped');
    worker?.terminate(); worker = null;
    for (const w of waiting.values()) { cache.delete(w.key); w.reject(error); }
    waiting.clear();
  };
  worker ??= Object.assign(new Worker(new URL('./preflight.worker.ts', import.meta.url), { type: 'module' }), {
    onmessage: (e: MessageEvent<PreflightOut>) => { waiting.get(e.data.id)?.resolve(e.data); waiting.delete(e.data.id); },
    onerror: fail, onmessageerror: fail,
  });
  const id = ++seq;
  const msg: PreflightIn = { id, ...mesh(o), matrix: [...m], firstLayer: firstLayer(cfg), threshold, waves };
  p = new Promise<PreflightOut>((resolve, reject) => waiting.set(id, { resolve, reject, key }));
  worker.postMessage(msg, [msg.positions.buffer, msg.index.buffer]);
  if (cache.size > 64) cache.delete(cache.keys().next().value!);
  cache.set(key, p);
  return p;
}

type Fix = NonNullable<Issue['fix']>;
const withSettings = (s: State, id: number, patch: Config) => ({ objects: s.objects.map((o) => (o.id === id ? { ...o, settings: { ...o.settings, ...patch } } : o)) });
const settingsFix = (label: string, id: number, patch: Config): Fix => ({
  label, run: () => undoable(label, () => setState((s) => withSettings(s, id, patch))),
});
const flattest = new WeakMap<THREE.BufferGeometry, { pose: string; normal: THREE.Vector3 | null }>();
function flattestNormal(o: PlateObject, inst: PlateObject['instances'][number]): THREE.Vector3 | null {
  const linear = linearOf(o, inst), pose = linear.elements.join(), known = flattest.get(o.geometry);
  if (known?.pose === pose) return known.normal;
  const hull = (o.geometry.userData.hull as Float32Array | undefined) ?? (o.geometry.attributes.position.count <= 50_000 ? o.geometry.attributes.position.array : null);
  if (!hull) return null;
  const planes = layOnFacePlanes(hull, linear), best = largestPlane(planes), normal = best < 0 ? null : planes[best].normal;
  flattest.set(o.geometry, { pose, normal });
  return normal;
}
async function layFlat(o: PlateObject, cfg: Config, nozzle: number): Promise<Fix | null> {
  const inst = o.instances[0], normal = inst && flattestNormal(o, inst);
  if (!normal) return null;
  const turned = await analysis(layOnFace(o, inst.id, normal), cfg, nozzle).catch(() => null);
  if (!turned || turned.contact < POINT_CONTACT_MM2) return null;
  const next = (s: State) => ({ objects: s.objects.map((x) => (x.id === o.id ? layOnFace(x, inst.id, normal) : x)) });
  return { label: 'Lay flat', run: () => undoable('Lay flat', () => setState(next)) };
}

let issues: Issue[] = [];
const dismissed = new Set<string>();
const listeners = new Set<() => void>();
let version = 0;
const emit = () => { version++; listeners.forEach((l) => l()); };

async function check(s: State) {
  const mine = ++run;
  await threeReady;
  if (mine !== run) return;
  const printer = selectionValues(s, 'machine'), print = selectionValues(s, 'process'), nozzle = s.records.printers.find((p) => p.id === s.printer)?.nozzles[0]?.diameter;
  if (printer.state !== 'ready' || print.state !== 'ready' || !printer.status?.ok || !print.status?.ok || !nozzle) { issues = []; emit(); return; }
  const machine = printer.values;
  const area = bedArea(), height = num(machine.printable_height, 0);
  const out = area.length ? outsideBed(s.objects, area, height) : new Set<number>();
  const turns = out.size ? turnsToFit(s) : null;
  const reach = outOfReach(s);
  const next: Issue[] = [];
  for (const o of s.objects) {
    if (o.project?.placeholder || o.instances.every((i) => i.printable === false)) continue;
    const cfg = objectValues(s, o.id).values, own = (o.geometry.index?.count ?? o.geometry.attributes.position.count) / 3;
    const placed = poseOf(o) + o.instances.map((i) => [i.x, i.y, i.z ?? 0, i.rotZ].map((n) => n.toFixed(2))).join();
    const push = (kind: IssueKind, tris: Uint32Array, fix: Fix | null, title?: string) => next.push({ key: `${o.id}:${kind}`, objectId: o.id, name: o.name, kind, title, tris,
      pose: kind === 'bed' || kind === 'floating' || kind === 'reach' ? placed : poseOf(o), fix: fix ?? undefined });
    const off = o.instances.find((i) => out.has(i.id));
    if (off) {
      const b = instanceBox(o, off), size = b.getSize(new THREE.Vector3());
      const xs = area.map((p) => p.x), ys = area.map((p) => p.y);
      const fits = size.x <= Math.max(...xs) - Math.min(...xs) && size.y <= Math.max(...ys) - Math.min(...ys) && size.z <= height;
      push('bed', new Uint32Array(), turns?.has(o.id) ? { label: 'Turn to fit', run: turnOntoBed } : fits ? { label: 'Arrange', run: () => arrangeAll(false) } : { label: 'Scale to fit', run: () => scaleToBuildVolume(o.id) });
    } else {
      const missed = o.instances.flatMap((i) => { const r = reach.get(i.id); return r ? [{ id: i.id, ...r }] : []; });
      if (missed.length) {
        const moves = new Map(missed.flatMap((m) => (m.move ? [[m.id, m.move] as const] : [])));
        const move = (st: State) => ({ objects: st.objects.map((x) => (x.id === o.id
          ? { ...x, instances: x.instances.map((i) => { const d = moves.get(i.id); return d ? { ...i, x: i.x + d[0], y: i.y + d[1] } : i; }) } : x)) });
        push('reach', new Uint32Array(), moves.size === missed.length ? { label: 'Move into reach', run: () => undoable('Move into reach', () => setState(move)) } : null, `Out of reach of ${nozzleLabel(s, missed[0].nozzle)}`);
      }
    }
    const lifted = o.instances.map((i) => instanceBox(o, i).min.z);
    if (!on(cfg.enable_support) && lifted.some((z) => z > firstLayer(cfg))) {
      const drop = (st: State) => ({ objects: st.objects.map((x) => (x.id === o.id ? { ...x, instances: x.instances.map((i) => { const z = instanceBox(x, i).min.z; return z > 0 ? { ...i, z: (i.z ?? 0) - z } : i; }) } : x)) });
      push('floating', new Uint32Array(), { label: 'Drop to bed', run: () => undoable('Drop to bed', () => setState(drop)) });
    }
    const supported = flag(cfg.enable_support), raft = num(cfg.raft_layers, 0) > 0;
    if (supported && (raft || String(cfg.brim_type) !== 'no_brim')) continue;
    const a = await analysis(o, cfg, nozzle).catch(() => null);
    if (mine !== run) return;
    if (!a) continue;
    const support = settingsFix('Add support', o.id, { enable_support: '1' });
    if (!raft && a.height > 2 && a.contact < POINT_CONTACT_MM2) {
      if (!supported) push('contact', new Uint32Array(), await layFlat(o, cfg, nozzle) ?? support);
      if (mine !== run) return;
    } else if (!raft && a.height > TALL_MM && a.contact < SMALL_FOOT_MM2 && String(cfg.brim_type) === 'no_brim')
      push('footprint', new Uint32Array(), settingsFix('Add brim', o.id, { brim_type: 'outer_only', brim_width: '5' }));
    if (supported || o.volumes?.some((v) => v.supportFins)) continue;
    const added = mode(cfg) === 'auto' && (cfg.nonplanar_auto_support === undefined || flag(cfg.nonplanar_auto_support));
    const floating = a.floating.filter((r) => !added || r.area < AUTO_SUPPORT_MM2);
    const falling = a.overhangs.filter((r) => !r.bridge && r.reach >= REACH_MM && r.area >= REGION_MM2);
    if (floating.length || falling.length)
      push('overhang', Uint32Array.from([...floating, ...falling].flatMap((r) => [...r.tris])).filter((t) => t < own), support, floating.length ? 'Starts in mid-air, no supports' : undefined);
  }
  issues = next;
  emit();
}

let run = 0, timer = 0, last: unknown[] = [];
subscribeStore(() => {
  const s = getState(), now = [s.objects, s.resolved, s.records.printers, s.projectPlates, s.plateIndex];
  if (now.every((v, i) => v === last[i])) return;
  last = now;
  clearTimeout(timer);
  timer = window.setTimeout(() => void check(getState()), 300);
});
void check(getState());

const seen = (i: Issue) => `${i.key}:${i.pose}`;
export const plateIssues = () => issues.filter((i) => !dismissed.has(seen(i)) && getState().objects.some((o) => o.id === i.objectId));
export function dismissIssue(issue: Issue) { dismissed.add(seen(issue)); emit(); }
export const subscribeIssues = (l: () => void) => { listeners.add(l); return () => { listeners.delete(l); }; };
export const issuesVersion = () => version;

let hovered: string | null = null;
export const hoveredIssue = () => hovered;
export function hoverIssue(key: string | null) { if (hovered !== key) { hovered = key; emit(); } }
