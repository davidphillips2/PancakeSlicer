import { selectionValues } from '../profiles/view';
import type { PresetType } from '../api/types';
import { loadTab, OPTIONS, splitKey, TABS, isHidden, tooltipsReady, type OptionMode, type TabDesc } from '../options';
import { lineMode, tabEnvironment } from '../settings-env';
import { effectiveConfig, getState, setState } from '../state/store';
import { condition, optionState, settingVisible } from '../visibility';
import { commonMode, hiddenReason } from '../settings/common';
import { isRetiredSetting } from '../profiles/capabilities';
import { focusSetting } from '../profiles/settings-focus';
import { display } from '../components/PresetDialogs';
import type { Command } from './registry';
import { SEP, joinParts } from '../separator';

export const TYPES: [PresetType, TabDesc['tab'], string, string][] = [
  ['machine', 'printer', 'Printer', 'printer'], ['filament', 'filament', 'Filament', 'filament'], ['process', 'process', 'Process', 'process'],
];
const MODE_NAME: Record<OptionMode, string> = { simple: 'Simple', advanced: 'Advanced', develop: 'Expert', developer: 'Develop' };

interface Entry {
  type: PresetType;
  key: string;
  page: string;
  group: string;
  label: string;
  title: string;
  tooltip: string;
  mode: OptionMode;
  path: string;
}

function buildIndex(): Entry[] {
  const out: Entry[] = [];
  for (const [type, tab] of TYPES) {
    const seen = new Set<string>();
    for (const page of TABS[tab]?.pages ?? []) for (const group of page.groups) for (const line of group.lines) for (const k of line.options) {
      const key = splitKey(k)[0], def = OPTIONS[key];
      if (!def || isHidden(key) || isRetiredSetting(key) || seen.has(key)) continue;
      seen.add(key);
      const label = (line.options.length > 1 || line.index_labels || line.indexed_columns ? def.label || line.label : line.label ?? def.label) || def.full_label || key;
      const tooltip = (line.tooltip && OPTIONS[line.tooltip]?.tooltip) || def.tooltip || '';
      const parts = [page.title, group.title, label].filter((p, i, a) => p && p !== a[i - 1]);
      out.push({ type, key, page: page.title, group: group.title, label, title: line.label && line.label !== label ? `${line.label}: ${label}` : label, tooltip, mode: lineMode(line, k) ?? def.mode, path: parts.join(' : ') });
    }
  }
  const names = out.map((e) => e.title);
  for (const e of out) if (e.group && names.indexOf(e.title) !== names.lastIndexOf(e.title)) e.title = `${e.group}: ${e.title}`;
  return out;
}

export function fuzzy(pattern: string, text: string): { score: number; hits: number[] } | null {
  const p = pattern.toLowerCase(), t = text.toLowerCase();
  const hits: number[] = [];
  let score = 0, j = 0, run = 0;
  for (let i = 0; i < t.length && j < p.length; i++) {
    if (t[i] !== p[j]) { run = 0; continue; }
    const wordStart = i === 0 || /[\s:_\-(/]/.test(t[i - 1]);
    score += 10 + (run ? 15 * run : 0) + (wordStart ? 20 : 0);
    run++;
    hits.push(i);
    j++;
  }
  if (j < p.length) return null;
  score -= Math.min(30, hits[0]) + 3 * (hits[hits.length - 1] - hits[0] + 1 - hits.length);
  return { score, hits };
}

interface Found { entry: Entry; score: number; via?: 'key' | 'tooltip' | 'problem' }

const MODE_BOOST: Partial<Record<OptionMode, number>> = { simple: 80, advanced: 20 };
const PRIMARY: Record<string, string> = {
  layer: 'layer_height', wall: 'wall_loops', perimeter: 'wall_loops', infill: 'sparse_infill_density', density: 'sparse_infill_density',
  support: 'enable_support', supports: 'enable_support', brim: 'brim_type', raft: 'raft_layers', skirt: 'skirt_loops', seam: 'seam_position',
  ironing: 'ironing_type', top: 'top_shell_layers', bottom: 'bottom_shell_layers', temperature: 'nozzle_temperature', temp: 'nozzle_temperature',
  bed: 'curr_bed_type', retraction: 'retraction_length', fan: 'fan_max_speed', speed: 'outer_wall_speed', vase: 'spiral_mode', spiral: 'spiral_mode',
};

const PROBLEMS: [RegExp, string][] = [
  [/(stuck|remov|scar|rough|fus|surface|hard|break|damag|ugly).*support|support.*(stuck|remov|scar|rough|fus|surface|hard|break|damag|ugly)|underside/, 'support_top_z_distance support_interface_top_layers support_interface_spacing support_type support_object_xy_distance'],
  [/string|\bhair|ooz|cobweb|wisp/, 'nozzle_temperature retraction_length wipe reduce_crossing_wall retraction_minimum_travel'],
  [/elephant|flar|splay|(bottom|base|first layer).*(bulg|wide|too big|squish)|bulg.*(bottom|base)/, 'elefant_foot_compensation textured_plate_temp hot_plate_temp initial_layer_print_height'],
  [/first layer.*(thin|thick|gap|hole|rough|squish|bad|ugly|problem|issue|mess)|(gap|hole|bad|ugly|rough|poor).*first layer/, 'initial_layer_print_height z_offset initial_layer_line_width initial_layer_speed'],
  [/warp|curl|peel|corners?.*(lift|up\b)|lift.*corner/, 'brim_type brim_width textured_plate_temp hot_plate_temp draft_shield'],
  [/stick|adhe|detach|loose|com(e|es|ing) off|lifts?\b|lifting|knock/, 'brim_type textured_plate_temp hot_plate_temp initial_layer_speed initial_layer_print_height raft_layers'],
  [/scar|scratch|drag|nozzle (hit|mark)/, 'z_hop reduce_crossing_wall retraction_length ironing_type'],
  [/pillow|(gap|hole|rough|bump|open|bad|ugly|lines).*\btop|\btop.*(gap|hole|rough|bump|open|bad|ugly|lines|not)/, 'top_shell_layers top_shell_thickness sparse_infill_density ironing_type top_surface_speed'],
  [/(gap|weak|thin).*infill|infill.*(gap|weak|thin|show|not|separat)/, 'infill_wall_overlap sparse_infill_density sparse_infill_line_width sparse_infill_speed sparse_infill_pattern'],
  [/gap.*corner|corner.*gap|leak|watertight/, 'ensure_vertical_shell_thickness wall_loops infill_wall_overlap top_shell_layers'],
  [/(hole|part|print|size|fit).*(small|tight|big|large|loose|tolerance)|(small|tight|big|large).*(hole|fit)|\bfits?\b|dimension|accura|toleranc|undersize|oversize|shrink/, 'xy_hole_compensation xy_contour_compensation precise_outer_wall filament_shrink elefant_foot_compensation'],
  [/under.?extru|gappy|missing line|click|skipp/, 'filament_flow_ratio filament_max_volumetric_speed nozzle_temperature'],
  [/over.?extru|too much plastic|messy/, 'filament_flow_ratio print_flow_ratio nozzle_temperature'],
  [/\bgaps?\b|(tiny|small|pin) ?holes|holes in/, 'wall_generator print_flow_ratio infill_wall_overlap gap_infill_speed'],
  [/(small|tiny|thin|fine).*(feature|detail|wall|text|part)|(feature|detail|wall|text).*(small|tiny|thin|missing|not print)/, 'wall_generator detect_thin_wall min_feature_size min_bead_width resolution'],
  [/ringing|ghost|rippl|vibrat|echo|\bvfa|zebra|\bwav/, 'outer_wall_acceleration outer_wall_speed default_acceleration outer_wall_jerk'],
  [/shift|slipp|misalign/, 'travel_speed default_acceleration travel_acceleration z_hop reduce_crossing_wall'],
  [/blob|\bzit|pimple|wart|bulge|seam/, 'seam_position seam_slope_type wipe_on_loops retraction_length pressure_advance'],
  [/\bband|layer lines|lines on|rough|wobbl|uneven|not smooth|artifact|inconsisten|surface (quality|finish)/, 'layer_height outer_wall_speed slow_down_layer_time wall_sequence'],
  [/split|separat|delamin|crack|weak|brittle|snap|fragile|break|strong/, 'wall_loops nozzle_temperature fan_max_speed brick_walls sparse_infill_density'],
  [/overheat|melt|mush|deform|too hot/, 'slow_down_layer_time fan_max_speed slow_down_min_speed nozzle_temperature'],
  [/\bsag|droop|(poor|bad|ugly|fail).*(bridg|overhang)|(bridg|overhang).*(poor|bad|ugly|fail)/, 'bridge_flow bridge_speed overhang_fan_speed enable_overhang_speed enable_support'],
  [/spaghetti|collaps|falls?\b|falling|fell|toppl|in (the )?air/, 'enable_support support_threshold_angle brim_type'],
  [/too long|too slow|takes|faster/, 'layer_height sparse_infill_density wall_loops outer_wall_speed filament_max_volumetric_speed'],
  [/waste|poop/, 'flush_into_infill flush_into_support flush_into_objects prime_tower_width'],
  [/nois|loud|quiet/, 'default_acceleration travel_acceleration travel_speed fan_max_speed'],
];

function search(index: Entry[], query: string): Found[] {
  const q = query.trim();
  if (!q) return [];
  const words = q.toLowerCase().split(/\s+/);
  const stem = q.length > 3 && /[^s]s$/i.test(q) ? q.slice(0, -1).toLowerCase() : '';
  const typed = q.toLowerCase(), named = index.some((e) => e.label.toLowerCase().includes(typed) || e.key.includes(typed));
  const fixes = named ? [] : PROBLEMS.find(([problem]) => problem.test(typed))?.[1].split(' ') ?? [];
  const found: Found[] = [];
  for (const entry of index) {
    if (fixes.includes(entry.key)) { found.push({ entry, score: 1e4 - fixes.indexOf(entry.key), via: 'problem' }); continue; }
    const own = fuzzy(q, entry.label), path = fuzzy(q, entry.path);
    const label = own && (!path || own.score >= path.score) ? own : path;
    const lower = entry.label.toLowerCase();
    let at = lower.indexOf(q.toLowerCase());
    if (at < 0 && stem) at = lower.indexOf(stem);
    const bonus = at < 0 ? 0 : 120 + (at === 0 ? 60 : 0) - entry.label.length + (MODE_BOOST[entry.mode] ?? 0);
    let best: Found | null = label && (label.score > 90 || at >= 0 || q.length < 4 && label.score > 40) ? { entry, score: label.score + bonus } : null;
    const key = entry.key.toLowerCase();
    if (words.every((w) => key.includes(w)) && (!best || best.score < 150)) best = { entry, score: 150 + (key === q.toLowerCase() ? 100 : 0), via: 'key' };
    if (!best && q.length >= 3 && words.every((w) => entry.tooltip.toLowerCase().includes(w))) best = { entry, score: 40, via: 'tooltip' };
    if (best && (PRIMARY[q.toLowerCase()] ?? PRIMARY[stem]) === entry.key) best.score += 400;
    if (best && !(fixes.length && at < 0 && !best.via)) found.push(best);
  }
  return found.sort((a, b) => b.score - a.score || a.entry.path.localeCompare(b.entry.path)).slice(0, 40);
}

function hiddenBySettings(entry: Entry, tab: TabDesc['tab']): string | undefined {
  const s = getState();
  const slot = s.dialog?.type === 'filament' ? s.dialog.slot : 0;
  const env = tabEnvironment(s, entry.type, slot, 'developer');
  const desc = TABS[tab]!;
  const page = desc.pages.find((p) => p.title === entry.page);
  const group = page?.groups.find((g) => g.title === entry.group);
  if ((page?.condition && condition(page.condition, env) === false) || (group?.condition && condition(group.condition, env) === false)
    || optionState({ ...desc, visibility: desc.visibility.filter((r) => r.options.some((o) => splitKey(o)[0] === entry.key)) }, env)[entry.key]?.visible === false)
    return 'hidden by settings';
  return undefined;
}

function reveal(entry: Entry) {
  const s = getState();
  const patch: Parameters<typeof setState>[0] = { presetUx: null };
  if (entry.type === 'process') Object.assign(patch, { dialog: null, tab: 'prepare' });
  else if (s.dialog?.type !== entry.type) patch.dialog = { type: entry.type, slot: 0 };
  setState(patch);
  focusSetting(entry.type, entry.key, entry.title, entry.mode);
}

function valueOf(e: Entry): string {
  const s = getState(), slot = e.type === 'filament' && s.dialog?.type === 'filament' ? s.dialog.slot : 0;
  if (selectionValues(s, e.type, slot).state !== 'ready') return '';
  const v = effectiveConfig(s, e.type, slot)[e.key];
  if (v === undefined || OPTIONS[e.key]?.multiline || /gcode|filament(_id)?$/.test(e.key)) return '';
  const text = display(e.key, v as never);
  const unit = OPTIONS[e.key]?.sidetext;
  return text.length > 24 ? '' : unit && !/^[a-z]/i.test(text) && !/%$/.test(text) && !text.endsWith(unit) && !/ or /.test(unit) ? `${text} ${unit}` : text;
}

let loading: Promise<Entry[]> | null = null;
export function loadSettings(): Promise<Entry[]> {
  return loading ??= Promise.all(TYPES.map(([, tab]) => loadTab(tab))).then(tooltipsReady).then(() => buildIndex());
}

export async function settingCommands(query: string): Promise<Command[]> {
  const all = await loadSettings();
  const s = getState();
  return search(all, query).map((f, i) => {
    const { entry } = f;
    const shown = settingVisible(entry.type, entry.key, s, entry.mode);
    const tab = TYPES.find(([t]) => t === entry.type)!;
    const reason = shown ? hiddenBySettings(entry, tab[1])
      : hiddenReason(entry.key, s, entry.type) ?? MODE_NAME[commonMode(entry.type, entry.key, s, entry.mode)];
    return {
      id: `setting.${entry.type}.${entry.key}`,
      title: entry.title,
      group: 'Setting',
      detail: joinParts([valueOf(entry), `${tab[2]}${SEP}${entry.page}`, reason]),
      keywords: `${entry.path} ${entry.key}`,
      boost: (shown ? 200 : 0) + (f.via === 'tooltip' ? -150 : f.via === 'problem' ? 300 : 0) - i,
      run: () => reveal(entry),
    };
  });
}
