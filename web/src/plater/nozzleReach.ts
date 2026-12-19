import type * as THREE from 'three';
import type { Config } from '../api/types';
import { feedOf, slotExtruder } from '../printers/feeds';
import type { PrinterRecord } from '../profiles/records';
import { printerPreset, type State } from '../state/store';
import { T3 } from '../three-runtime';
import { bedBounds, boxInArea, instanceBox, parsePoints, volumeBox } from './geometry';

export interface Strip { x0: number; y0: number; x1: number; y1: number }
export interface Unreached { nozzle: number; move: [number, number] | null }

const EPS = 1e-3;

export function nozzleStrips(bed: THREE.Vector2[], areas: THREE.Vector2[][]): Strip[] {
  if (bed.length < 3) return [];
  const b = bedBounds(bed), out: Strip[] = [];
  for (const area of areas) {
    if (area.length < 3) continue;
    const a = bedBounds(area), lo = a.min.max(b.min), hi = a.max.min(b.max);
    if (lo.x - b.min.x > EPS) out.push({ x0: b.min.x, y0: b.min.y, x1: lo.x, y1: b.max.y });
    if (b.max.x - hi.x > EPS) out.push({ x0: hi.x, y0: b.min.y, x1: b.max.x, y1: b.max.y });
    if (lo.y - b.min.y > EPS) out.push({ x0: lo.x, y0: b.min.y, x1: hi.x, y1: lo.y });
    if (b.max.y - hi.y > EPS) out.push({ x0: lo.x, y0: hi.y, x1: hi.x, y1: b.max.y });
  }
  return out;
}

export function nozzleAreas(config: Config | undefined): THREE.Vector2[][] {
  const v = config?.extruder_printable_area;
  const groups = Array.isArray(v) ? (v.some((g) => String(g).includes('#')) ? v.join(',').split('#') : v.map(String)) : typeof v === 'string' ? v.split('#') : [];
  if (groups.length < 2) return [];
  const areas = groups.map((g) => parsePoints(g));
  return nozzleStrips(parsePoints(config?.printable_area), areas).length ? areas : [];
}

const record = (s: State) => s.records.printers.find((p) => p.id === s.printer) as PrinterRecord | undefined;

export function nozzleLabel(s: State, nozzle: number): string {
  const name = feedOf(record(s)?.model)?.nozzles?.[nozzle];
  return name ? `the ${name.toLowerCase()} nozzle` : `nozzle ${nozzle + 1}`;
}

export function outOfReach(s: State): Map<number, Unreached> {
  const out = new Map<number, Unreached>(), areas = nozzleAreas(printerPreset(s)?.config), printer = record(s);
  if (!areas.length || !printer || printer.nozzles.length < 2) return out;
  const shift = (lo: number, hi: number, min: number, max: number) => (lo < min ? min - lo : hi > max ? max - hi : 0);
  for (const o of s.objects) {
    if (o.project?.placeholder) continue;
    const parts = (o.volumes ?? []).filter((v) => v.type === 'part');
    const modifiers = (o.volumes ?? []).filter((v) => v.type === 'modifier' && v.extruder);
    for (const inst of o.instances) {
      if (inst.printable === false) continue;
      const b = instanceBox(o, inst);
      // a modifier only prints where it overlaps the object, so clip its box to the object's
      const clipped = modifiers.flatMap((v): [number, THREE.Box3][] => {
        const box = volumeBox(o, inst, v).clone().intersect(b);
        return box.isEmpty() ? [] : [[v.extruder, box]];
      });
      const pieces: [number, THREE.Box3][] = [[o.extruder || 1, instanceBox({ ...o, volumes: [] }, inst)],
        ...parts.map((v): [number, THREE.Box3] => [v.extruder || o.extruder || 1, volumeBox(o, inst, v)]), ...clipped];
      const min = new T3.Vector2(-Infinity, -Infinity), max = new T3.Vector2(Infinity, Infinity);
      let missed: number | undefined;
      for (const [slot, box] of pieces) {
        const k = slotExtruder(printer, printer.nozzles.length, slot - 1);
        if (k === undefined || !(areas[k]?.length >= 3)) continue;
        const a = bedBounds(areas[k]);
        min.max(a.min), max.min(a.max);
        if (missed === undefined && !boxInArea(box, areas[k])) missed = k;
      }
      if (missed === undefined) continue;
      const fits = b.max.x - b.min.x <= max.x - min.x + EPS && b.max.y - b.min.y <= max.y - min.y + EPS;
      out.set(inst.id, { nozzle: missed, move: fits ? [shift(b.min.x, b.max.x, min.x, max.x), shift(b.min.y, b.max.y, min.y, max.y)] : null });
    }
  }
  return out;
}
