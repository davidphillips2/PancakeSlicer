import { OPTIONS } from './options';
import { bareName, type EngineWarning } from './engine-warnings';

const n = (v: unknown) => Number(v).toLocaleString('en-US');
const motion = (p: Record<string, unknown>, what: string) => {
  const name = optionName(p.option);
  return name.toLowerCase().includes(what) ? name : `${name} ${what}`;
};
const capped = (p: Record<string, unknown>, what: string) => `${motion(p, what)} is capped to the printer's limit${p.limit != null ? ` (${p.limit})` : ''}`;
const optionName = (key: unknown) => typeof key === 'string' ? OPTIONS[key]?.full_label || OPTIONS[key]?.label || key : 'A setting';
const WARNING_TEXTS: Record<string, ((p: Record<string, unknown>) => string) | null> = {
  curved_tops_head_strike_planar: () => 'Some curved areas were kept flat so the print head stays clear',
  curved_tops_all_struck_planar: () => 'Printed with flat layers because the print head would bump into every curved top',
  curved_tops_restored_planar: () => 'Printed with flat layers because no curved top was left',
  curved_tops_zaa_flat: () => 'Tops printed flat instead of contoured so the print head stays clear',
  curved_top_unreachable: () => 'Some curved areas were kept flat so the print head stays clear',
  curved_top_flat_share: (p) => `${n(p.percent)}% of the curved top prints with flat layers`,
  curved_shells_only: () => 'Only the top shells are curved; the whole part could not be',
  conformal_flat_fallback: (p) => `Printed with flat layers so the print head doesn't bump the part (${n(p.moves)} potential collisions avoided)`,
  conformal_stepped_top: (p) => `${n(p.area_mm2)} mm² of the curved top steps between layers—a smaller layer height prints it smooth`,
  smooth_morph_flat: null,
  smooth_morph_limited: () => 'Smooth morph was limited on this part',
  stress_flat: () => 'Stress-aligned layers would hit the part, so it printed flat',
  stress_limited: () => 'Stress-aligned layers were limited on this part',
  stress_infill_skipped: () => 'Infill is even, the stress could not be worked out',
  stress_walls_skipped: () => 'No extra walls were added',
  stress_loads_missing: () => 'No load is marked, so the stress is a guess',
  auto_morph_to_curved_tops: () => 'Auto printed Curved tops so the nozzle stays clear',
  auto_printed_curved: () => 'Auto printed it curved',
  auto_switched_flat: (p) => `Switched from ${p.method === 'oneshot' ? 'One-shot' : 'Auto'} to flat layers`,
  nozzle_contacts_planar: () => 'Printed with flat layers and support so the nozzle stays clear',
  slant_flat: () => 'Slant printed it with flat layers',
  multiplanar_auto: () => 'Auto printed it in several planes',
  rotary_planar: () => 'Printed with flat layers on the rotary axis',
  filament_changes_not_reduced: () => 'Fewer filament changes had no effect',
  sublayer_walls_skipped: () => 'Half-height walls were skipped',
  loop_pile_skipped: () => 'Loop pile skipped',
  brick_walls_skipped: () => 'Brick walls were skipped',
  purge_inside_skipped: () => 'Purge inside the part had no effect—it needs one nozzle, all parts printed together and no flushing into objects',
  brick_walls_limited: () => 'Brick walls stop below the curved tops',
  base_too_small: () => 'This part will fall over even with a weighed down base',
  brace_no_room: () => 'No room for tear-off braces beside this part',
  insert_pauses_no_command: () => 'This printer has no pause command, so nut and magnet pockets close without stopping. Add one under Machine G-code.',
  insert_pauses_skipped: () => 'No pauses for nuts and magnets, they only work when printing by layer',
  part_sways: (p) => p.slowed ? `Slowed above ${n(p.height)} mm because it sways on the moving bed—turned ${n(p.turn)}° it would not`
    : `Sways on the moving bed above ${n(p.height)} mm—${p.turn ? `turn it ${n(p.turn)}° or ` : ''}${p.unset ? 'set a normal printing acceleration so it can be slowed' : 'turn on Steady tall parts'}`,
  vase_waves_skipped: () => 'Rim waves skipped',
  vase_waves_limited: (p) => `Rim height lowered to ${p.height} mm`,
  atom_toolpath_note: () => 'Note from the imported toolpath',
  head_profile_fallback: () => "This printer's head shape isn't known, so a generic one was used for clearance",
  object_path_conflict: (p) => `Toolpaths for ${p.first} and ${p.second} overlap near Z ${n(p.height)} mm—move them farther apart or merge them.`,
  clearance_hits: (p) => `${n(p.moves)} moves would hit the printed part`,
  clearance_repaired: () => 'Curved moves were adjusted so the print head stays clear',
  clearance_repair_summary: () => 'Curved moves were adjusted so the print head stays clear',
  clearance_residual_hits: (p) => `${n(p.moves)} curved moves still brush the printed part`,
  wave_hits: (p) => `${n(p.moves)} wave moves would hit the printed part`,
  mesh_repaired: () => 'Auto-repaired mesh on import',
  floating_regions: () => 'Floating overhangs detected—try rotating the model or turning on supports',
  floating_cantilever: () => 'Floating cantilever detected—try rotating the model or turning on supports',
  large_overhangs: () => 'Large overhangs detected—try rotating the model or turning on supports',
  may_need_support: () => 'This part needs support',
  support_added: (p) => `Support added so it doesn't float (${n(p.volume_mm3)} mm³)`,
  empty_layers: () => 'Some layers came out empty—part of the model is paper-thin or needs a mesh repair',
  xy_compensation_ignored_color: () => "XY size compensation isn't used on color-painted objects",
  xy_compensation_ignored_fuzzy: () => "XY size compensation isn't used on fuzzy-skin-painted objects",
  brim_clipped: () => 'Part of the brim was clipped at the bed edge—move the objects inward for a full brim',
  priming_region_close: () => 'The print is very close to the priming area—make sure nothing collides',
  precise_seam: () => 'Precise seam could not be used everywhere',
  belt_purge_overflow: () => "The belt purge tower can't absorb all the purge—widen it or reduce flushing volumes",
  imex_mode_fallback: () => 'Printing in Primary mode: the chosen tool mode has no tools assigned',
  temperature_lines_suspect: () => 'Heads up: some temperature commands in the G-code look off',
  outside_print_volume: (p) => p.part === 'prime_tower' ? 'The prime tower is partly outside the printable area' : 'Part of the print is taller than the printer can reach',
  jerk_capped: (p) => capped(p, 'jerk'),
  acceleration_capped: (p) => capped(p, 'acceleration'),
  junction_deviation_capped: (p) => capped(p, 'junction deviation'),
  jerk_low: (p) => `${motion(p, 'jerk')} is very low, which can leave ripples or blobs on curved walls`,
  sla_drilling_failed: () => "The holes couldn't be drilled into the model",
  sla_drilling_partial: () => "Some holes couldn't be drilled into the model",
  sla_hollowing_unsuitable: () => "This model can't be hollowed",
  object_warning: null,
};
const WITH_DETAIL = new Set(['curved_top_flat_share', 'curved_shells_only', 'smooth_morph_limited', 'stress_limited', 'stress_infill_skipped', 'stress_walls_skipped', 'auto_printed_curved', 'auto_switched_flat',
  'slant_flat', 'multiplanar_auto', 'rotary_planar', 'filament_changes_not_reduced', 'sublayer_walls_skipped', 'loop_pile_skipped', 'brick_walls_skipped', 'brick_walls_limited', 'vase_waves_skipped', 'vase_waves_limited', 'atom_toolpath_note', 'may_need_support',
  'precise_seam', 'imex_mode_fallback', 'clearance_hits', 'clearance_repair_summary', 'clearance_residual_hits', 'head_profile_fallback']);

export function warningText(w: EngineWarning): string | null {
  if (w.code === 'object_warning' || w.code === 'settings_warning') return w.detail ?? null;
  if (!(w.code in WARNING_TEXTS)) return `The slicer reported a warning (${w.code.replace(/_/g, ' ')})`;
  return WARNING_TEXTS[w.code]?.(w.params ?? {}) ?? null;
}
const keepsDetail = (w: EngineWarning) => (!(w.code in WARNING_TEXTS) && w.code !== 'settings_warning') || WITH_DETAIL.has(w.code);
export interface PlainWarning {
  object?: string;
  code: string;
  text: string | null;
  detail?: string;
  setting?: string;
}

export function plainWarnings(warnings: EngineWarning[], objectNames: string[]): PlainWarning[] {
  const names = new Set(objectNames.map(bareName).filter(Boolean));
  const floating = new Set(warnings.filter((w) => w.code === 'floating_regions').map((w) => w.object));
  return warnings.filter((w) => w.code !== 'empty_layers' || !floating.has(w.object)).map((w) => {
    const named = !w.object && w.code === 'object_warning' ? /^(.+?): (.+)$/s.exec(w.detail ?? '') : null;
    if (named && names.has(bareName(named[1]))) return { object: bareName(named[1]), code: w.code, text: named[2] };
    const object = w.object && names.has(bareName(w.object)) ? bareName(w.object) : w.object;
    return { ...(object ? { object } : {}), code: w.code, text: warningText(w), ...(w.code === 'part_sways' && !w.params?.slowed ? { setting: w.params?.unset ? 'default_acceleration' : 'steady_tall_parts' } : {}), ...(keepsDetail(w) && w.detail ? { detail: w.params?.option ? `${optionName(w.params.option)}: ${w.detail}` : w.detail } : {}) };
  });
}

export const RISKS = new Set(['object_warning', 'clearance_hits', 'clearance_residual_hits']);
export const riskTexts = (warnings: EngineWarning[] | undefined, objectNames: string[]) =>
  [...new Set(plainWarnings(warnings ?? [], objectNames).flatMap((w) => w.text && RISKS.has(w.code) ? [w.text] : []))];
export const detailTexts = (warnings: EngineWarning[] | undefined, objectNames: string[]) =>
  [...new Set(plainWarnings(warnings ?? [], objectNames).flatMap((w) => [...w.text && !RISKS.has(w.code) ? [w.text] : [], ...w.detail ? [w.detail] : []]))];
