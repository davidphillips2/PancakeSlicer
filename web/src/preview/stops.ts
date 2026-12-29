import type { SliderTick } from '../components/PreviewSliders';
import type { PreviewData } from './data';
import { MoveType } from './format';

export type StopKind = 'pause' | 'filament';
export interface Stops { pause: number[]; filament: number[] }

const MAX_FILAMENT_TICKS = 40;
const cache = new WeakMap<PreviewData, Stops>();

export function previewStops(d: PreviewData): Stops {
  const kept = cache.get(d);
  if (kept) return kept;
  const printed = (i: number) => (d.type[i] & 0x7f) === MoveType.Extrude && d.role[i] !== 0 && d.role[i] !== 18;
  let first = 1, last = d.loaded - 1;
  while (first < d.loaded && !printed(first)) ++first;
  while (last > first && !printed(last)) --last;
  const stops: Stops = { pause: [], filament: [] };
  for (const i of d.optionIds) {
    if (i <= first || i >= last) continue;
    const type = d.type[i] & 0x7f;
    if (type === MoveType.ToolChange) stops.filament.push(i);
    else if (type >= MoveType.ColorChange && type <= MoveType.CustomGCode) stops.pause.push(i);
  }
  if (d.done) cache.set(d, stops);
  return stops;
}

export function nextStop(stops: number[], at: number, forward: boolean): number | null {
  if (!stops.length) return null;
  return forward ? stops.find((i) => i > at) ?? stops[0] : stops.filter((i) => i < at).at(-1) ?? stops[stops.length - 1];
}

export function filamentTicks(d: PreviewData, taken: SliderTick[]): SliderTick[] {
  if (!d.done) return [];
  const used = new Set(taken.map((t) => t.layer)), colors = d.meta.extruder_colors ?? [], ticks: SliderTick[] = [];
  for (const i of previewStops(d).filament) {
    const layer = d.layerAt(i);
    if (used.has(layer)) continue;
    used.add(layer);
    const e = d.extruder.length ? d.extruder[i] : 0;
    ticks.push({ layer, color: colors[e] ?? 'var(--ink-3)', title: `Filament ${e + 1}`, sliced: true });
  }
  return ticks.length <= MAX_FILAMENT_TICKS ? ticks : [];
}

export function moveAtLine(d: PreviewData, line: number): number {
  let lo = 1, hi = d.loaded - 1;
  while (lo < hi) {
    const mid = (lo + hi + 1) >> 1;
    if (d.gcode[mid] <= line) lo = mid; else hi = mid - 1;
  }
  return lo;
}
