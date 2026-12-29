import { useEffect, useRef, useSyncExternalStore } from 'react';
import { appUrl } from './app-url';
import { mutation, type ApiError } from './api/access';
import { blobDigest, withBlobs } from './api/blobs';
import type { Config, ConfigValue } from './api/types';
import { savePreferences, preferenceJson } from './saved-preferences';
import { ADAPTIVE, ADAPTIVE_SOURCE, WALLS } from './plater/stressLoads';
import { effectiveConfig, type PlateObject, type State } from './state/store';

export const STRESS_FILE = 'nonplanar_stress_file', STRESS_THRESHOLD = 'nonplanar_stress_threshold', STRESS_RATIO = 'nonplanar_stress_tension_ratio';

export interface StressField {
  summary: { loaded_pct: number; tension_pct: number; peak_mpa: number; threshold_mpa: number };
  bbox: { min: [number, number, number]; max: [number, number, number]; size: [number, number, number] };
  vectors: { pos: number[]; dir: number[]; cls: number[]; mag: number[]; voxel: number };
}
export interface StressQuery { sha256: string; threshold: number; tension_ratio: number }
interface StressAnswer { field?: StressField; error?: string; pending?: boolean }

const NAMES = 'stress-file-names';
const answers = new Map<string, StressAnswer>();
const files = new Map<string, File>();
const listeners = new Set<() => void>();
const emit = () => listeners.forEach((l) => l());
export const subscribeAnswers = (l: () => void) => (listeners.add(l), () => void listeners.delete(l));

const text = (v: ConfigValue | undefined) => String((Array.isArray(v) ? v[0] : v) ?? '').trim();
const number = (v: ConfigValue | undefined, fallback: number, min: number, max: number) => {
  const n = Number(text(v) || fallback);
  return Number.isFinite(n) ? Math.min(max, Math.max(min, n)) : fallback;
};
export const stressDigest = (value: ConfigValue | undefined) => /^(?:sha256:|input\/)?([0-9a-f]{64})(?:\.frd)?$/.exec(text(value))?.[1] ?? null;
export const stressName = (digest: string) => files.get(digest)?.name ?? preferenceJson<Record<string, string>>(NAMES, {})[digest] ?? 'Stress result';

export function stressQuery(config: Config): StressQuery | null {
  const sha256 = stressDigest(config[STRESS_FILE]);
  return sha256 === null ? null : { sha256, threshold: number(config[STRESS_THRESHOLD], 0.3, 0.05, 0.95), tension_ratio: number(config[STRESS_RATIO], 0.5, 0, 5) };
}

export function followsStress(s: State): (o: PlateObject) => boolean {
  const mode = text(effectiveConfig(s, 'process').nonplanar_mode);
  return (o) => (text(o.settings.nonplanar_mode) || mode) === 'stress';
}

const isOn = (v: ConfigValue | undefined) => ['1', 'true'].includes(text(v));
export function readsStressFile(s: State): (o: PlateObject) => boolean {
  const process = effectiveConfig(s, 'process'), layers = followsStress(s);
  return (o) => layers(o) || (s.gizmo === 'loads' || isOn(o.settings[ADAPTIVE] ?? process[ADAPTIVE]) || Number(text(o.settings[WALLS] ?? process[WALLS])) > 0) && text(o.settings[ADAPTIVE_SOURCE] ?? process[ADAPTIVE_SOURCE]) === 'file';
}

let previews = true;
export const canPreviewStress = () => previews;
export function previewUnsupported() {
  previews = false;
  emit();
}

const keyOf = (q: StressQuery) => `${q.sha256}:${q.threshold}:${q.tension_ratio}`;
export const stressAnswer = (q: StressQuery | null) => (q ? answers.get(keyOf(q)) : undefined);

async function post(q: StressQuery): Promise<StressField> {
  const response = await mutation(appUrl('/api/stress/inspect'), { method: 'POST', headers: { 'Content-Type': 'application/json' }, body: JSON.stringify(q) }, false, undefined, undefined, true);
  return response.json() as Promise<StressField>;
}

function keep(key: string, answer: StressAnswer) {
  answers.delete(key);
  answers.set(key, answer);
  for (const [old, a] of answers) {
    if (answers.size <= 12) break;
    if (!a.pending && old !== key) answers.delete(old);
  }
  emit();
}

export async function inspectStress(q: StressQuery): Promise<void> {
  const key = keyOf(q), known = answers.get(key);
  if (known) return;
  keep(key, { pending: true });
  const file = files.get(q.sha256);
  try {
    keep(key, { field: file ? await withBlobs([file], () => post(q)) : await post(q) });
  } catch (error) {
    const { code, message } = error as ApiError;
    keep(key, { error: code === 'blob_missing' ? 'This file is no longer on the server. Attach it again.' : message || 'The stress file could not be read' });
  }
}

export async function attachStress(file: File, config: Config): Promise<string> {
  if (!/\.frd$/i.test(file.name)) throw new Error('Choose a CalculiX .frd file');
  const sha256 = await blobDigest(file);
  const q = stressQuery({ ...config, [STRESS_FILE]: `sha256:${sha256}` })!;
  const field = await withBlobs([file], () => post(q));
  files.set(sha256, file);
  for (const key of [...answers.keys()]) if (key.startsWith(sha256)) answers.delete(key);
  keep(keyOf(q), { field });
  const names = Object.entries(preferenceJson<Record<string, string>>(NAMES, {})).filter(([digest]) => digest !== sha256).slice(-19);
  savePreferences({ [NAMES]: Object.fromEntries([...names, [sha256, file.name]]) });
  return `sha256:${sha256}`;
}

export function useStressAnswer(q: StressQuery | null): StressAnswer {
  const key = q ? keyOf(q) : '';
  const answer = useSyncExternalStore(subscribeAnswers, () => answers.get(key));
  const last = useRef<{ sha256: string; field: StressField } | null>(null);
  if (q && answer?.field) last.current = { sha256: q.sha256, field: answer.field };
  useEffect(() => {
    if (!q || answers.has(key)) return;
    const timer = setTimeout(() => void inspectStress(q), 300);
    return () => clearTimeout(timer);
  }, [key]);
  if (answer?.field || answer?.error) return answer;
  return { pending: !!q, field: q && last.current?.sha256 === q.sha256 ? last.current.field : undefined };
}
