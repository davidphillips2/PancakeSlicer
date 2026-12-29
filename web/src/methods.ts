import { useSyncExternalStore } from 'react';
import { plateJob, runJob } from './actions';
import { slice, summarize } from './flow/slice';
import { stopAutoSlice } from './flow/auto-slice';
import type { Config } from './api/types';
import { MODE_LABELS } from './nonplanar-mode';
import { methodAvailability } from './profiles/method-context';
import { methodSelectionProblem } from './profiles/capabilities';
import { plateSignature } from './slice-input';
import { undoable } from './state/history';
import { effectiveConfig, getState, setState, type JobView, type State } from './state/store';

const METHODS = ['off', 'nonplanar_top', 'conformal_layers', 'smooth_morph', 'slant'];
const KEY = 'nonplanar_mode';

interface Variant { method: string; label: string; apply(s: State): Partial<State> }

export type MethodRun = Variant & (
  | { state: 'waiting' }
  | { state: 'running'; pct: number; queued: boolean }
  | { state: 'done'; job: JobView }
  | { state: 'failed'; error: string }
  | { state: 'canceled' });

export interface MethodsSession { title: string; stiffness: boolean; runs: MethodRun[]; original: JobView }

let session: MethodsSession | null = null;
let stops: (() => void)[] = [];
let generation = 0;
const listeners = new Set<() => void>();
const emit = () => { for (const l of listeners) l(); };
const update = (method: string, run: Partial<MethodRun>) => {
  if (!session) return;
  session = { ...session, runs: session.runs.map((r) => (r.method === method ? { ...r, ...run } as MethodRun : r)) };
  emit();
};

export const methodsOpen = () => !!session;

export function useMethods(): MethodsSession | null {
  return useSyncExternalStore((l) => (listeners.add(l), () => void listeners.delete(l)), () => session);
}

const without = (c: Config | undefined) => {
  if (!c || !(KEY in c)) return c;
  const { [KEY]: _, ...rest } = c;
  return rest;
};

function withMethod(s: State, method: string): Partial<State> {
  const unedited = effectiveConfig({ ...s, dirty: { ...s.dirty, process: {} } }, 'process');
  const process = String(unedited[KEY] ?? 'off') === method ? without(s.dirty.process)! : { ...s.dirty.process, [KEY]: method };
  return {
    dirty: { ...s.dirty, process },
    objects: s.objects.map((o) => o.settings[KEY] === undefined && !o.volumes?.some((v) => v.settings?.[KEY] !== undefined) && !o.ranges?.some((r) => r.settings[KEY] !== undefined) ? o : {
      ...o, settings: without(o.settings)!,
      ...(o.volumes && { volumes: o.volumes.map((v) => (v.settings ? { ...v, settings: without(v.settings)! } : v)) }),
      ...(o.ranges && { ranges: o.ranges.map((r) => ({ ...r, settings: without(r.settings)! })) }),
    }),
    projectPlates: s.projectPlates.map((p) => (p.index === s.plateIndex && KEY in p.settings ? { ...p, settings: without(p.settings)! } : p)),
  };
}

export function comparedMethods(s = getState()): string[] {
  const availability = methodAvailability(s);
  return METHODS.filter((m) => m !== 'slant' || availability.allowedModes.includes(m));
}

const shifted = (c: Config, base: Config, change: (c: Config) => Config) => {
  const next = change({ ...base, ...c });
  return Object.fromEntries(Object.entries(c).map(([k, v]) => [k, next[k] ?? v]));
};

function withStrength(s: State, change: (c: Config) => Config): Partial<State> {
  const base = effectiveConfig(s, 'process');
  const settings = <T extends { settings?: Config }>(o: T): T => (o.settings ? { ...o, settings: shifted(o.settings, base, change) } : o);
  return {
    dirty: { ...s.dirty, process: { ...s.dirty.process, ...change(base) } },
    objects: s.objects.map((o) => ({ ...settings(o), ...(o.volumes && { volumes: o.volumes.map(settings) }), ...(o.ranges && { ranges: o.ranges.map(settings) }) })),
  };
}

function keepStrength(s: State, wanted: Partial<State>, keys: string[]): Partial<State> {
  const picked = (c?: Config): Config => Object.fromEntries(keys.filter((k) => c && k in c).map((k) => [k, c![k]]));
  const settings = <T extends { settings?: Config }>(o: T, from?: { settings?: Config }): T => (from?.settings ? { ...o, settings: { ...o.settings, ...picked(from.settings) } } : o);
  return {
    dirty: { ...s.dirty, process: { ...s.dirty.process, ...picked(wanted.dirty!.process) } },
    objects: s.objects.map((o) => {
      const from = wanted.objects!.find((w) => w.id === o.id);
      return from ? { ...settings(o, from), ...(o.volumes && { volumes: o.volumes.map((v, i) => settings(v, from.volumes?.[i])) }), ...(o.ranges && { ranges: o.ranges.map((r, i) => settings(r, from.ranges?.[i])) }) } : o;
    }),
  };
}

function strengthVariants(s: State): Variant[] {
  const n = (c: Config, key: string) => parseFloat(String(c[key])) || 0;
  const more = (key: string, by: number) => (c: Config): Config => ({ [key]: String(n(c, key) + by) });
  const now = { ...effectiveConfig(s, 'process'), ...(s.objects.length === 1 && s.objects[0].settings) };
  const walls = n(now, 'wall_loops'), infill = n(now, 'sparse_infill_density'), top = n(now, 'top_shell_layers'), bottom = n(now, 'bottom_shell_layers');
  const variant = (method: string, label: string, change: (c: Config) => Config): Variant => {
    const wanted = withStrength(s, change), keys = Object.keys(change(effectiveConfig(s, 'process')));
    return { method, label, apply: (state) => keepStrength(state, wanted, keys) };
  };
  return [
    variant('now', `${walls} walls, ${infill}% infill`, () => ({})),
    variant('walls', `${walls + 2} walls`, more('wall_loops', 2)),
    variant('shells', `${top + 2} top, ${bottom + 2} bottom layers`, (c) => ({ ...more('top_shell_layers', 2)(c), ...more('bottom_shell_layers', 2)(c) })),
    infill > 25 ? variant('lighter', `${walls + 2} walls, 15% infill`, (c) => ({ ...more('wall_loops', 2)(c), sparse_infill_density: '15%' }))
      : variant('infill', `${infill + 25}% infill`, (c) => ({ sparse_infill_density: `${Math.min(100, n(c, 'sparse_infill_density') + 25)}%` })),
  ];
}

const methodVariants = (s: State): Variant[] => comparedMethods(s).map((method) => ({ method, label: MODE_LABELS[method] ?? method, apply: (state) => withMethod(state, method) }));

export const sliceAllMethods = () => sliceEach('All methods', methodVariants);
export const compareStrength = () => sliceEach('Walls or infill', strengthVariants, true);

async function sliceEach(title: string, variants: (s: State) => Variant[], stiffness = false) {
  stopAll();
  const s = getState(), api = s.api;
  if (!api || !s.objects.length) return;
  const mine = ++generation;
  session = { title, stiffness, runs: variants(s).map((v) => ({ ...v, state: 'waiting' })), original: session?.original ?? s.job };
  emit();
  stopAutoSlice();
  setState({ tab: 'preview' });
  const availability = methodAvailability(s);
  for (const { method, apply } of session.runs) {
    if (mine !== generation) return;
    const next = { ...s, ...apply(s) } as State;
    const signature = plateSignature(next);
    const problem = methodSelectionProblem(availability, effectiveConfig(next, 'process'));
    if (problem) { update(method, { state: 'failed', error: problem.reason }); continue; }
    const job = getState().job;
    if (job.state === 'done' && !job.stale && job.plateSignature === signature && (!stiffness || stiffnessOf(job) != null)) { finished(method, job); continue; }
    const request = await plateJob(next, false).catch((e: unknown) => String((e as Error)?.message ?? e));
    if (mine !== generation) return;
    if (request === null || typeof request === 'string') { update(method, { state: 'failed', error: request ?? 'Not sliced' }); continue; }
    update(method, { state: 'running', pct: 0, queued: true });
    await new Promise<void>((submitted) => {
      stops.push(runJob(api, { ...request, priority: 'low', ...(stiffness && { stiffness }) }, signature, {
        progress: ({ id, pct, stage }) => { if (id) submitted(); if (mine === generation) update(method, { state: 'running', pct, queued: stage === 'queued' }); },
        done: (j) => { submitted(); if (mine === generation) finished(method, j); },
        failed: (error) => { submitted(); if (mine === generation) update(method, { state: 'failed', error }); },
      }));
    });
  }
}

export function stiffnessOf(job: JobView): number | null {
  if (getState().objects.some((o) => o.geometry.userData.printInPlaceGap != null)) return null;
  const parts = job.status?.record?.stiffness as { share: number }[] | undefined;
  return parts?.length ? Math.min(...parts.map((p) => p.share)) : null;
}

function finished(method: string, job: JobView) {
  update(method, { state: 'done', job });
  const shown = getState().job;
  if (!(shown.state === 'done' && shown.status)) viewMethod(method);
}

function stopAll() {
  ++generation;
  for (const stop of stops) stop();
  stops = [];
}

export function cancelMethods() {
  stopAll();
  if (!session) return;
  session = { ...session, runs: session.runs.map((r) => (r.state === 'waiting' || r.state === 'running' ? { ...r, state: 'canceled' } as MethodRun : r)) };
  emit();
}

export function viewMethod(method: string) {
  const run = session?.runs.find((r) => r.method === method);
  if (run?.state === 'done') setState({ job: { ...run.job, stale: run.job.plateSignature !== plateSignature(getState()) } });
}

export function keepMethod(method: string) {
  const run = session?.runs.find((r) => r.method === method);
  if (run?.state !== 'done') return;
  undoable(session!.stiffness ? run.label : `Slicing method ${run.label}`, () => setState((s) => run.apply(s)));
  const job = { ...run.job, stale: run.job.plateSignature !== plateSignature(getState()) };
  setState({ job });
  if (!job.stale) slice.send({ type: 'RESTORE', result: { signature: job.plateSignature!, job, summary: summarize(job), at: Date.now() } });
  close();
}

export function closeMethods() {
  const original = session?.original;
  if (original && getState().job.id !== original.id)
    setState({ job: original.state === 'done' ? { ...original, stale: original.plateSignature !== plateSignature(getState()) } : original });
  close();
}

function close() {
  stopAll();
  session = null;
  emit();
}
