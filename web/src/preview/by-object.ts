import { objectLabels } from '../plater/object-names';
import type { PreviewData } from './data';

export interface ObjectTotal { name: string; timeS: number; grams: number }
interface RecordObject { id?: number; name?: string; instances?: { shift_mm?: number[] }[] }

const done = new WeakMap<PreviewData, ObjectTotal[]>();

export function objectTotals(d: PreviewData, record: Record<string, unknown> | undefined, gramsPerMm: number[], totalS: number, totalG: number): ObjectTotal[] {
  const kept = done.get(d);
  if (kept) return kept;
  const objects = ((record?.objects ?? []) as RecordObject[]).map((o, i) => ({ id: o.id ?? i, name: o.name ?? 'Object', instances: o.instances ?? [] }));
  if (!d.done || !d.states || objects.length < 2) return [];
  const names = objectLabels(objects), totals = new Map(objects.map((o) => [o.id, { name: names.get(o.id)!, timeS: 0, grams: 0 }]));
  let restS = totalS, restG = totalG;
  for (const { timeS, mmByExtruder, box } of d.labelStats.values()) {
    let grams = 0;
    for (let e = 0; e < mmByExtruder.length; ++e) grams += (mmByExtruder[e] ?? 0) * (gramsPerMm[e] ?? 0);
    let best = Infinity, owner = objects[0].id;
    for (const o of objects) for (const { shift_mm: at } of o.instances) {
      if (!at) continue;
      const away = Math.hypot(at[0] - (box[0] + box[2]) / 2, at[1] - (box[1] + box[3]) / 2);
      if (away < best) (best = away), (owner = o.id);
    }
    const total = totals.get(owner)!;
    total.timeS += timeS;
    total.grams += grams;
    restS -= timeS;
    restG -= grams;
  }
  const rows = d.labelStats.size ? [...totals.values(), { name: 'Shared', timeS: Math.max(0, restS), grams: Math.max(0, restG) }] : [];
  done.set(d, rows);
  return rows;
}
