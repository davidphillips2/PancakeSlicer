import { getState, subscribeStore } from '../state/store';

export const VOXEL_MM = 2;
const KEEP = 12;


export interface ResultNumbers {
  time: number | null;
  grams: number | null;
  supportGrams: number | null;
  layers: number | null;
}

export interface Occupancy {
  support: Set<number>;
  shell: Set<number>;
}

export interface SliceResult {
  id: string;
  signature?: string;
  at: number;
  record?: Record<string, unknown>;
  numbers: ResultNumbers;
  occupancy?: Occupancy;
}

let results: SliceResult[] = [];
const listeners = new Set<() => void>();
const emit = () => {
  results = [...results];
  for (const l of listeners) l();
};

export const getResult = (id: string | undefined) => (id ? results.find((r) => r.id === id) : undefined);

const num = (v: unknown) => (typeof v === 'number' && Number.isFinite(v) ? v : typeof v === 'string' && v.trim() !== '' && Number.isFinite(Number(v)) ? Number(v) : null);

function recordNumbers(record: Record<string, unknown> | undefined): Pick<ResultNumbers, 'time' | 'grams'> {
  const r = record as { text_summary?: Record<string, unknown>; totals?: Record<string, unknown>; statistics?: Record<string, unknown> } | undefined;
  return { time: num(r?.totals?.estimated_time_s) ?? num(r?.text_summary?.estimated_time_s), grams: num(r?.statistics?.total_weight_g) };
}

export function noteResult(id: string, record: Record<string, unknown> | undefined, signature?: string) {
  const known = getResult(id);
  if (known) {
    if (record && !known.record) {
      known.record = record;
      known.numbers = { ...known.numbers, ...recordNumbers(record) };
    }
    if (results[results.length - 1] !== known) results = [...results.filter((r) => r !== known), known];
    emit();
    return;
  }
  results.push({ id, signature, at: Date.now(), record, numbers: { ...recordNumbers(record), supportGrams: null, layers: null } });
  if (results.length > KEEP) results.splice(0, results.length - KEEP);
  emit();
}

let lastId: string | undefined;
subscribeStore(() => {
  const j = getState().job;
  if (j.state === 'done' && j.id && j.id !== lastId) {
    lastId = j.id;
    noteResult(j.id, j.status?.record, j.plateSignature);
  }
});
{
  const j = getState().job;
  if (j.state === 'done' && j.id) noteResult((lastId = j.id), j.status?.record, j.plateSignature);
}

export const voxelCentre = (k: number): [number, number, number] => {
  const ix = k % 1000, iy = Math.floor(k / 1000) % 1000, iz = Math.floor(k / 1e6);
  return [(ix - 500 + 0.5) * VOXEL_MM, (iy - 500 + 0.5) * VOXEL_MM, (iz + 0.5) * VOXEL_MM];
};








