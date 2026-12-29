import { unescapeConfigString } from '../config-values';
import type { ConfigValue } from '../api/types';

export const ADAPTIVE = 'adaptive_stress_infill', ADAPTIVE_SOURCE = 'adaptive_stress_source';
export const ADAPTIVE_MAX = 'adaptive_stress_max_density', LOADS = 'adaptive_stress_loads', WALLS = 'adaptive_stress_walls';

export type P3 = [number, number, number];
export interface StressRegion { points: P3[]; radius: number; force?: P3 }
export type LoadCase = 'cantilever' | 'top';
export interface StressLoads { anchors: StressRegion[]; loads: StressRegion[]; size?: P3; preset?: LoadCase }

const vector = (v: unknown): v is P3 => Array.isArray(v) && v.length === 3 && v.every(Number.isFinite);
const region = (v: unknown, load: boolean): v is StressRegion => {
  const r = v as StressRegion | null;
  return !!r && Array.isArray(r.points) && r.points.length > 0 && r.points.every(vector) && r.radius > 0 && (!load || vector(r.force) && r.force.some((f) => f !== 0));
};

const read = new Map<string, StressLoads | null>();
export function readLoads(value: ConfigValue | undefined): StressLoads | null {
  const text = String((Array.isArray(value) ? value[0] : value) ?? '').trim();
  if (!text) return null;
  const known = read.get(text);
  if (known !== undefined) return known;
  let loads: StressLoads | null = null;
  try {
    const raw = JSON.parse(text.includes('\\"') ? unescapeConfigString(text) : text) as Partial<StressLoads>;
    const anchors = (raw.anchors ?? []).filter((r) => region(r, false)), forces = (raw.loads ?? []).filter((r) => region(r, true));
    if (anchors.length + forces.length) loads = { anchors, loads: forces, ...(vector(raw.size) ? { size: raw.size } : {}), ...(raw.preset === 'cantilever' || raw.preset === 'top' ? { preset: raw.preset } : {}) };
  } catch {
    loads = null;
  }
  if (read.size > 64) read.clear();
  read.set(text, loads);
  return loads;
}

export const writeLoads = (l: StressLoads | null): string => l && l.anchors.length + l.loads.length ? JSON.stringify(l) : '';

export const sameSize = (a: P3, b: P3) => a.every((v, k) => Math.abs(v - b[k]) <= Math.max(0.5, 0.02 * v));

export function loadsText(value: ConfigValue | undefined): string {
  const l = readLoads(value);
  if (!l) return 'None';
  return [l.anchors.length ? `${l.anchors.length} fixed` : '', l.loads.length ? `${l.loads.length} load${l.loads.length === 1 ? '' : 's'}` : ''].filter(Boolean).join(', ');
}
