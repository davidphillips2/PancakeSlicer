import { useSyncExternalStore } from 'react';
import type { ApiError } from './api/access';
import type { Config, ConfigValue } from './api/types';
import { DEMO } from './demo/config';
import { OPTIONS } from './options';
import { meshSignature, plateDescription, plateJson } from './plater/geometry';
import { buildHeat, dropHeat, type Heat, type HeatViews } from './plater/stressHeat';
import { ADAPTIVE, ADAPTIVE_MAX, ADAPTIVE_SOURCE, WALLS } from './plater/stressLoads';
import { stressObject, stressShown, subscribeStress } from './plater/stressOverlay';
import { aloneOnBed, firstLayer, jobFields } from './slice-input';
import { effectiveConfig, getState, subscribeStore, type PlateObject, type State } from './state/store';
import { canPreviewStress, followsStress, previewUnsupported, readsStressFile, stressDigest, STRESS_FILE } from './stress';

interface RawObject { index: number; cell: number; min: [number, number, number]; size: [number, number, number]; stress: string; level?: string; strips?: string; no_strips?: string; strength?: number; error?: string }
interface RawPreview { schema: string; objects: RawObject[] }

export type AdaptiveSource = 'auto' | 'loads' | 'file';
export interface StressPlan { on: boolean; source: AdaptiveSource; low: number; high: number; walls: number; loops: number }
export interface StressPreview { state: 'off' | 'busy' | 'ready' | 'failed'; object?: number; heat?: Heat; error?: string }

const text = (v: ConfigValue | undefined) => String((Array.isArray(v) ? v[0] : v) ?? '').trim();
const percent = (v: ConfigValue | undefined, fallback: number) => { const n = parseFloat(text(v)); return Number.isFinite(n) ? n : fallback; };
export function stressPlan(config: Config): StressPlan {
  const source = text(config[ADAPTIVE_SOURCE]);
  return { on: !!OPTIONS[ADAPTIVE] && ['1', 'true'].includes(text(config[ADAPTIVE])), source: source === 'loads' || source === 'file' ? source : 'auto',
    low: percent(config.sparse_infill_density, 0), high: percent(config[ADAPTIVE_MAX], 50),
    walls: OPTIONS[WALLS] ? percent(config[WALLS], 0) : 0, loops: percent(config.wall_loops, 2) };
}
export const infillRuns = (p: StressPlan) => p.on && p.low > 0 && p.low < p.high;
export const wallsRun = (p: StressPlan) => p.walls > 1 && p.loops > 1 && p.low > 0 && p.low < 100;

const GIZMOS = new Set(['none', 'move', 'rotate', 'scale', 'loads']), SHAPED_BY = new Set(['Strength', 'Quality']);
export const stressValues = (s: State, o: PlateObject): Config => ({ ...effectiveConfig(s, 'process'), ...o.settings });

function wanted(s: State): PlateObject | null {
  if (DEMO || !s.api || s.api.mock || s.project || s.tab !== 'prepare' || !(stressShown() || s.gizmo === 'loads') || !canPreviewStress() || !GIZMOS.has(s.gizmo)) return null;
  const o = stressObject(s);
  if (!o || o.project || followsStress(s)(o)) return null;
  const values = stressValues(s, o), plan = stressPlan(values);
  return (s.gizmo === 'loads' || infillRuns(plan) || wallsRun(plan)) && (plan.source !== 'file' || stressDigest(values[STRESS_FILE])) ? o : null;
}

export const alone = (o: PlateObject, s: State) => aloneOnBed({ ...o, instances: [{ ...o.instances[0], rotZ: 0 }] }, s);

function keyOf(s: State, o: PlateObject): string {
  const process = Object.entries(effectiveConfig(s, 'process')).filter(([k]) => SHAPED_BY.has(OPTIONS[k]?.category ?? ''));
  return JSON.stringify([plateDescription([alone(o, s)], firstLayer(s), readsStressFile(s)), meshSignature(o), process, s.printer]);
}

const kept = new Map<string, Heat>(), failed = new Map<string, string>();
const listeners = new Set<() => void>();
let current: StressPreview = { state: 'off' }, key = '', seen: unknown[] = [], timer: ReturnType<typeof setTimeout> | undefined;
let running: { abort: AbortController; id?: string; stop?: () => void } | null = null;
export const stressPreview = () => current;
export const subscribeStressPreview = (l: () => void) => (listeners.add(l), () => void listeners.delete(l));
export const useStressPreview = () => useSyncExternalStore(subscribeStressPreview, stressPreview);
function show(next: StressPreview) {
  current = next;
  listeners.forEach((l) => l());
}

function stop() {
  const r = running;
  running = null;
  if (!r) return;
  r.abort.abort();
  r.stop?.();
  if (r.id) void getState().api?.cancel(r.id, true).catch(() => undefined);
}

function keep(at: string, heat: Heat) {
  kept.set(at, heat);
  for (const [old, h] of kept) {
    if (kept.size <= 8) break;
    if (old === at || h === current.heat) continue;
    kept.delete(old);
    dropHeat(h);
  }
}

function decode(raw: RawPreview | undefined): RawObject & { views: HeatViews } {
  const o = raw?.schema === 'pancake.stress-preview.v1' ? raw.objects?.[0] : undefined;
  if (!o) throw new Error('No stress came back for this part');
  if (o.error) throw new Error(o.error);
  const cells = o.size.reduce((a, b) => a * b, 1), views: HeatViews = {};
  for (const [view, text] of [['stress', o.stress], ['infill', o.level], ['walls', o.strips]] as const) {
    if (!text) continue;
    views[view] = Uint8Array.from(atob(text), (c) => c.charCodeAt(0));
    if (views[view].length !== cells) throw new Error('The stress preview could not be read');
  }
  if (!(o.cell > 0) || !cells || !views.stress) throw new Error('The stress preview could not be read');
  return { ...o, views };
}

async function request(at: string, id: number) {
  const s = getState(), o = s.objects.find((x) => x.id === id);
  if (!s.api || !o) return;
  stop();
  const mine: NonNullable<typeof running> = { abort: new AbortController() };
  running = mine;
  const fail = (error: unknown) => {
    if (running !== mine) return;
    running = null;
    if ((error as ApiError)?.code === 'stress_preview_unsupported') { previewUnsupported(); return show({ state: 'off' }); }
    const message = error instanceof Error ? error.message : String(error);
    failed.set(at, message);
    if (key === at) show({ state: 'failed', object: id, error: message });
  };
  try {
    const { plate, files } = await plateJson([alone(o, s)], firstLayer(s), readsStressFile(s));
    if (running !== mine) return;
    const job = await s.api.submit({ ...jobFields(s), events: [], plate, files, output: 'gcode', priority: 'low', stress_preview: true }, mine.abort.signal);
    if (running !== mine) return void s.api.cancel(job, true).catch(() => undefined);
    mine.id = job;
    mine.stop = s.api.events(job, {
      progress: () => undefined,
      done: (status) => {
        if (running !== mine) return;
        try {
          const { cell, min, size, views, strength, no_strips } = decode(status.record as unknown as RawPreview | undefined);
          running = null;
          const heat = buildHeat(o, { cell, min, size }, views, strength, no_strips);
          keep(at, heat);
          if (key === at) show({ state: 'ready', object: id, heat });
        } catch (error) {
          fail(error);
        }
      },
      error: (message, code) => fail(Object.assign(new Error(message), { code })),
    });
  } catch (error) {
    fail(error);
  }
}

function sync() {
  const s = getState(), inputs = [s.objects, s.selected, s.dirty, s.resolved, s.projectPresets, s.process, s.printer, s.tab, s.records, s.gizmo, s.api, s.project, stressShown(), canPreviewStress()];
  if (inputs.every((v, i) => v === seen[i])) return;
  seen = inputs;
  const o = wanted(s);
  if (!o) {
    clearTimeout(timer);
    key = '';
    stop();
    if (current.state !== 'off') show({ state: 'off' });
    return;
  }
  const next = keyOf(s, o);
  if (next === key) return;
  key = next;
  clearTimeout(timer);
  stop();
  const heat = kept.get(next), error = failed.get(next);
  if (heat) { kept.delete(next); kept.set(next, heat); return show({ state: 'ready', object: o.id, heat }); }
  if (error) return show({ state: 'failed', object: o.id, error });
  show({ state: 'busy', object: o.id, heat: current.object === o.id ? current.heat : undefined });
  timer = setTimeout(() => void request(next, o.id), 400);
}

export function startStressPreview(): () => void {
  const stops = [subscribeStore(sync), subscribeStress(sync)];
  sync();
  return () => {
    stops.forEach((off) => off());
    clearTimeout(timer);
    stop();
    seen = [];
    key = '';
  };
}
