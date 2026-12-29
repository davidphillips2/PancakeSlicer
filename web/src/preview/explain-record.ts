import { recordConfig, styleName } from '../style-names';

type Rec = Record<string, unknown>;

const MIN_FLAT_ROW_MM2 = 2;
interface Patch { kind?: string; area_mm2?: number | null; shells?: number | null; reason_tags?: string[]; object_id?: number }
interface CurvedLayers { source?: string; layers?: number; refused?: string }


const FLAT_NAMES: Record<string, string> = {
  steep: 'Steep area', steep_strip: 'Steep strip', narrow: 'Narrow groove', head: 'Head clearance', flat: 'Flat area',
  edge: 'Edge', near_bed: 'Near bed', outline: 'Ragged outline', bottom: 'Underside',
};

const REASONS: Record<string, string> = {
  steep: 'too steep for the nozzle here',
  steep_strip: 'too steep for the nozzle here',
  narrow: 'too narrow',
  head: 'printhead would bump the part here',
  flat: 'already flat',
  edge: 'too close to an edge',
  near_bed: 'too close to the bed',
  outline: 'outline is too jagged to curve cleanly',
  bottom: 'it faces down',
};
export const reasonText = (tag: string) => REASONS[tag] ?? 'kept flat';
const overhangTag = (tags: string[]) => tags.some((t) => t.startsWith('overhang') || t === 'bottom');

export interface FlatArea { name: string; reason: string; area: number }

export interface RecordSummary {
  mode: string;
  style: string;
  curved: boolean;
  part: string;
  topCurved: number;
  topFlat: number;
  shells: number;
  overhangs: number;
  bridges: number;
  flat: FlatArea[];
  wholePart: { source: string; layers?: number } | null;
  refusedWhy: string | null;
  verifier: { ran: boolean; hits: number; closest: number | null; uncalibrated: boolean } | null;
  topErrorMm: number | null;
  timeS: number | null;
  grams: number | null;
}

const num = (v: unknown): number | null => (typeof v === 'number' && Number.isFinite(v) ? v : typeof v === 'string' && v.trim() && Number.isFinite(Number(v)) ? Number(v) : null);

type ReportTop = { curved_top_mm2?: number; curved_share?: number; planar_top_mm2?: number; flat_top_mm2?: number };
function reportTop(o: ReportTop): { curved: number; total: number } | null {
  const curved = num(o.curved_top_mm2), share = num(o.curved_share);
  if (curved == null || share == null) return null;
  return share > 0 ? { curved, total: curved / share } : { curved: 0, total: curved + (num(o.planar_top_mm2) ?? 0) + (num(o.flat_top_mm2) ?? 0) };
}
const reportedObjects = (record: Rec) => ((((record.nonplanar_report ?? {}) as Rec).objects ?? []) as ReportTop[]);

export function wholePartLayers(record: Rec | undefined): boolean {
  const objects = ((record?.nonplanar_report as Rec | undefined)?.objects ?? []) as { patches?: { kind?: string }[] }[];
  return objects.some((o) => o.patches?.some((p) => p.kind === 'volume' || p.kind === 'field'));
}

export function readRecord(record: Rec | undefined): RecordSummary | null {
  if (!record || record.status === 'error') return null;
  const inputs = (record.inputs ?? {}) as Rec;
  const totals = (record.totals ?? {}) as Rec;
  const text = (record.text_summary ?? {}) as Rec;
  const objects = (record.objects ?? []) as { name?: string; mode?: string; deform?: string; curved_layers?: CurvedLayers }[];
  const patches = (((record.results ?? {}) as Rec).patches ?? []) as Patch[];
  const styleKeys = recordConfig(inputs, objects);
  const mode = String(styleKeys.nonplanar_mode);
  const style = styleName(styleKeys);
  const accepted = patches.filter((p) => p.kind !== 'fallback');
  const fallback = patches.filter((p) => p.kind === 'fallback');
  const curvedTime = (num(text.nonplanar_extrude_time_s) ?? 0) + (num(text.nonplanar_other_time_s) ?? 0);
  const timed = text.nonplanar_extrude_time_s !== undefined;
  const sum = (ps: Patch[]) => ps.reduce((a, p) => a + (num(p.area_mm2) ?? 0), 0);
  const flatByTag = new Map<string, number>();
  for (const p of fallback) {
    const tags = p.reason_tags?.length ? p.reason_tags : ['untagged'];
    if (overhangTag(tags)) continue;
    if (!((num(p.area_mm2) ?? 0) >= 0.05)) continue;
    flatByTag.set(tags[0], (flatByTag.get(tags[0]) ?? 0) + (num(p.area_mm2) ?? 0));
  }
  const top = accepted.filter((p) => p.kind === 'top');
  const cl = objects.map((o) => o.curved_layers).find((c) => c && typeof c === 'object');
  const volumeOnly = accepted.length > 0 && accepted.every((p) => p.kind === 'volume' && num(p.area_mm2) == null);
  const wholePart = cl && !cl.refused && (cl.layers ?? 1) > 0 ? { source: String(cl.source ?? style), layers: cl.layers }
    : !cl && volumeOnly ? { source: style } : null;
  const v = totals.verifier as Rec | undefined;
  const names = [...new Set(objects.map((o) => String(o.name ?? '').replace(/\.[^.]+$/, '')).filter(Boolean))];
  const stats = record.statistics as Rec | undefined;
  const native = reportedObjects(record).map(reportTop).filter((t) => t != null);
  const topCurved = native.length ? native.reduce((a, t) => a + t.curved, 0) : sum(top);
  const topFlat = native.length ? native.reduce((a, t) => a + t.total - t.curved, 0) : [...flatByTag.values()].reduce((a, b) => a + b, 0);
  return {
    mode,
    style,
    curved: timed ? curvedTime > 0 : accepted.length > 0,
    part: names.length === 1 ? `your ${names[0]}` : 'your parts',
    topCurved,
    topFlat,
    shells: top.reduce((m, p) => Math.max(m, num(p.shells) ?? 0), 0),
    overhangs: accepted.filter((p) => p.kind === 'overhang').length,
    bridges: accepted.filter((p) => p.kind === 'bridge').length,
    flat: [...flatByTag].filter(([, area]) => area >= MIN_FLAT_ROW_MM2)
      .map(([tag, area]) => ({ name: FLAT_NAMES[tag] ?? 'Kept flat', reason: reasonText(tag), area })).sort((a, b) => b.area - a.area),
    wholePart,
    refusedWhy: cl?.refused ? String(cl.refused) : null,
    verifier: v && v.ran ? {
      ran: true,
      hits: num(v.hit_moves) ?? 0,
      closest: num(v.min_clearance_mm),
      uncalibrated: ((v.omissions ?? []) as string[]).some((o) => /not been calibrated|uncalibrated/i.test(o)),
    } : null,
    topErrorMm: num(totals.whole_top_rms_mm),
    timeS: num(totals.estimated_time_s) ?? num(text.estimated_time_s),
    grams: num(stats?.total_weight_g),
  };
}

export const microns = (mm: number | null) => (mm == null ? '–' : `${Math.round(mm * 1000)} µm`);
export const grams = (g: number | null) => (g == null ? '–' : `${g.toFixed(2)} g`);
export const supportText = (g: number | null) => (g == null ? '–' : g > 0 ? `${g.toFixed(2)} g` : '0 g');
export const area = (mm2: number) => `${mm2 < 10 ? mm2.toFixed(1) : Math.round(mm2)} mm²`;

export type PlanarLimit = 'access' | 'head_unknown' | 'angle' | 'height' | 'area' | 'budget' | 'base' | 'hits';
export interface ObjectResult { name: string; style: string; fact: string; curved: boolean; ledge: boolean; pct: number | null;
  topMm2: number;
  printedFlat: boolean;
  flatWhy?: string;
  limit?: { kind: PlanarLimit; capDeg: number | null; reachableDeg: number | null;
    accessBy?: 'nozzle' | 'head' };
  tops?: { candidates: number; kept: number; dropped: string[] };
  slant?: { angle: number; dir: number; asked: number; why?: string } }

export function objectResults(record: Rec | undefined): ObjectResult[] {
  if (!record || record.status === 'error') return [];
  const inputs = (record.inputs ?? {}) as Rec;
  const base = recordConfig(inputs);
  const patches = (((record.results ?? {}) as Rec).patches ?? []) as Patch[];
  const objects = (record.objects ?? []) as { id?: number; name?: string; mode?: string; deform?: string; curved_layers?: CurvedLayers }[];
  const reported = reportedObjects(record) as (ReportTop & { name?: string; patches?: Patch[];
    planar_limit?: PlanarLimit; curved_max_angle_deg?: number; reachable_slope_deg?: number; curved_extrusion_length_mm?: number;
    planar_fallback_reason?: string; access_by?: string; curved_surfaces_candidates?: number; curved_surfaces_kept?: number;
    curved_top_budget?: { patches?: { dropped?: boolean; reason?: string }[] }; slant?: SlantReport })[];
  const contexts = ((((record.model_context ?? {}) as Rec).objects ?? []) as { name?: string; effective_settings?: Rec }[]);
  const byName = new Map<string, { ids: Set<number>; mode: string; deform?: string; cl?: CurvedLayers }>();
  for (const o of objects) {
    const name = String(o.name ?? '');
    const e = byName.get(name) ?? { ids: new Set<number>(), mode: String(o.mode ?? inputs.mode ?? 'off'), deform: o.deform, cl: o.curved_layers };
    if (o.id != null) e.ids.add(o.id);
    byName.set(name, e);
  }
  const out: ObjectResult[] = [];
  for (const [name, o] of byName) {
    if (o.mode === 'off') continue;
    const style = styleName({ ...base, nonplanar_mode: o.mode, ...(o.deform ? { nonplanar_deform: o.deform } : {}) });
    let mine = patches.filter((p) => p.object_id != null && o.ids.has(p.object_id));
    const native = mine.length ? undefined : reported.find((r) => r.name === name);
    if (native) mine = native.patches ?? [];
    const footprints = (kinds: string[]) => {
      const seen = new Set<number>();
      let total = 0;
      for (const p of mine) {
        const a = num(p.area_mm2) ?? 0;
        if (!kinds.includes(String(p.kind)) || a <= 0 || seen.has(Math.round(a * 100))) continue;
        seen.add(Math.round(a * 100));
        total += a;
      }
      return total;
    };
    const ledge = footprints(['overhang', 'bridge']);
    const why = reported.find((r) => r.name === name), reportedTop = why && reportTop(why);
    const top = reportedTop ? reportedTop.curved : mine.filter((p) => p.kind === 'top').reduce((a, p) => a + (num(p.area_mm2) ?? 0), 0);
    const flat = reportedTop ? reportedTop.total - reportedTop.curved
      : mine.filter((p) => p.kind === 'fallback' && !overhangTag(p.reason_tags?.length ? p.reason_tags : ['untagged']) && (num(p.area_mm2) ?? 0) >= 0.05)
        .reduce((a, p) => a + (num(p.area_mm2) ?? 0), 0);
    const share = top / (top + flat);
    const pct = top >= 1 ? Math.min(flat > 0 || share < 1 ? 99 : 100, Math.max(1, Math.round(100 * share))) : 0;
    let fact: string;
    if (o.cl && !o.cl.refused && (o.cl.layers ?? 1) > 0) fact = 'Full-part curved layers';
    else if (ledge >= 1 && ledge > top) fact = 'No support under ledge';
    else if (top >= 1) fact = `Curved top ${pct}%`;
    else fact = 'Flat top (prints normally)';
    const accessBy = why?.access_by === 'nozzle' || why?.access_by === 'head' ? (why.access_by as 'nozzle' | 'head') : undefined;
    const limit = why?.planar_limit && o.mode !== 'slant' ? { kind: why.planar_limit, capDeg: num(why.curved_max_angle_deg), reachableDeg: num(why.reachable_slope_deg), ...(accessBy ? { accessBy } : {}) } : undefined;
    const roads = num(why?.curved_extrusion_length_mm);
    const printedFlat = !!why && (why.planar_limit === 'hits' || !(o.cl && !o.cl.refused && (o.cl.layers ?? 1) > 0) && (roads != null ? roads <= 0 : !!why.planar_fallback_reason));
    const candidates = num(why?.curved_surfaces_candidates), kept = num(why?.curved_surfaces_kept);
    const tops = candidates != null && kept != null ? { candidates, kept, dropped: (why?.curved_top_budget?.patches ?? []).filter((p) => p.dropped).map((p) => String(p.reason ?? '')) } : undefined;
    const slant = o.mode === 'slant' && why?.slant ? slantResult(why.slant, contexts.find((c) => c.name === name)?.effective_settings?.nonplanar_slant_angle) : undefined;
    if (slant) {
      const flatWhy = why?.planar_fallback_reason?.replace(/ deg\b/g, '°');
      out.push({ name, style, fact: slant.angle > 0 ? slantFact(slant) : `Printed flat${flatWhy ? `: ${flatWhy}` : ''}`, curved: slant.angle > 0, ledge: false,
        pct: null, topMm2: 0, printedFlat: slant.angle <= 0, ...(flatWhy ? { flatWhy } : {}), slant });
      continue;
    }
    out.push({ name, style, fact, curved: !fact.startsWith('Flat'), ledge: ledge >= 1, pct, topMm2: top + flat, printedFlat,
      ...(printedFlat && why?.planar_fallback_reason ? { flatWhy: why.planar_fallback_reason } : {}), ...(limit ? { limit } : {}), ...(tops ? { tops } : {}) });
  }
  return out;
}

type SlantReport = { angle_deg?: number; direction_deg?: number; head_limit_deg?: number; angle_lowered_steps?: number; requested_deg?: number;
  full_tilt_mm?: number; limit?: string; limit_reason?: string };

function slantResult(r: SlantReport, setting: unknown): ObjectResult['slant'] {
  const angle = num(r.angle_deg) ?? 0, dir = num(r.direction_deg) ?? 0, head = num(r.head_limit_deg), steps = num(r.angle_lowered_steps) ?? 0;
  const set = num(r.requested_deg) ?? Number(setting);
  const asked = Number.isFinite(set) && set > 0 ? set : head ?? angle;
  if (angle > 0 && r.limit && r.limit_reason) return { angle, dir, asked, why: r.limit_reason.replace(/ deg\b/g, '°') };
  if (angle <= 0 || angle >= asked - 0.5) return { angle, dir, asked };
  const deg = (v: number) => `${Math.round(v)}°`;
  const why = steps > 0 ? `the print head met the part at steeper angles (${steps} ${steps === 1 ? 'step' : 'steps'} down)`
    : head != null && head < asked - 0.5 ? `the print head reaches ${deg(head)} toward ${deg(dir)}`
    : `the layers reach no more than ${deg(angle)} within half the part's height`;
  return { angle, dir, asked, why };
}

export function slantFact(s: NonNullable<ObjectResult['slant']>): string {
  const deg = (v: number) => `${Math.round(v * 10) / 10}°`;
  return `Slanted ${deg(s.angle)} toward ${deg(s.dir)}${s.angle < s.asked - 0.05 ? ` (asked ${deg(s.asked)})` : ''}${s.why ? `: ${s.why}` : ''}`;
}





export interface StressResult { name: string; score: number | null; flatScore: number | null; bead: number | null; flatBead: number | null;
  layer: number | null; flatLayer: number | null; loaded: number | null; peak: number | null }

export function stressResults(record: Rec | undefined): StressResult[] {
  if (!record || record.status === 'error') return [];
  return (reportedObjects(record) as (ReportTop & { name?: string; stress?: Rec })[]).flatMap(({ name, stress: s }) => s && typeof s === 'object' ? [{
    name: String(name ?? '').replace(/\.[^.]+$/, ''),
    score: num(s.bead_alignment_score), flatScore: num(s.flat_bead_alignment_score),
    bead: num(s.bead_angle_median_deg), flatBead: num(s.flat_bead_angle_median_deg),
    layer: num(s.layer_angle_median_deg), flatLayer: num(s.flat_layer_angle_median_deg),
    loaded: num(s.loaded_pct), peak: num(s.peak_mpa),
  }] : []);
}

export function curvedTopPercent(record: Rec | undefined): number | null {
  const tops = objectResults(record).filter((r) => r.pct != null && r.topMm2 >= 1);
  const total = tops.reduce((a, r) => a + r.topMm2, 0);
  if (!total) return null;
  const share = tops.reduce((a, r) => a + r.pct! * r.topMm2, 0) / total;
  return Math.min(tops.some((r) => r.pct! < 100) ? 99 : 100, Math.max(1, Math.round(share)));
}


export function nativeSurfaceSummary(record: Rec): string | null {
  const report = record.nonplanar_report as { objects?: {
    mode?: string; curved_top_area_fraction?: number; curved_top_area_denominator_mm2?: number;
    curved_extrusion_length_mm?: number;
  }[] } | undefined;
  const objects = report?.objects?.filter((o) => o.mode === 'nonplanar_top');
  if (!objects?.length) return null;
  if (objects.reduce((sum, o) => sum + (Number(o.curved_extrusion_length_mm) || 0), 0) <= 0) return null;
  const valid = objects.every((o) => Number.isFinite(o.curved_top_area_fraction));
  const area = objects.reduce((sum, o) => sum + (Number(o.curved_top_area_denominator_mm2) || 0), 0);
  const fraction = !valid ? null : objects.length === 1 ? objects[0].curved_top_area_fraction!
    : area > 0 && objects.every((o) => Number(o.curved_top_area_denominator_mm2) > 0)
      ? objects.reduce((sum, o) => sum + o.curved_top_area_fraction! * o.curved_top_area_denominator_mm2!, 0) / area : null;
  const coverage = fraction != null && fraction >= 0 && fraction <= 1 ? `${Math.round(fraction * 100)}% of top surface curved` : 'Curved top surfaces';
  return coverage;
}
