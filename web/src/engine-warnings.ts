import { selectionValues } from './profiles/view';
import type { State } from './state/store';

export interface EngineWarning { code: string; object?: string; params?: Record<string, unknown>; detail?: string }

export const bareName = (name: string) => name.replace(/\.(stl|obj|3mf|amf|step|stp|drc|ply|off)$/i, '');

export const warningKey = (w: EngineWarning) => `${w.code}|${w.object ?? ''}|${w.detail ?? ''}|${JSON.stringify(w.params ?? {})}`;

export function recordWarnings(record: Record<string, unknown> | undefined): EngineWarning[] {
  const typed = Array.isArray(record?.warnings) ? record.warnings : [];
  const legacy = Array.isArray(record?.object_warnings) ? record.object_warnings : [];
  const list = [...typed, ...legacy.flatMap((w): EngineWarning[] => typeof w === 'string' && w ? [{ code: 'object_warning', detail: w }] : [])];
  const seen = new Set<string>();
  return list.flatMap((w): EngineWarning[] => {
    if (!w || typeof w !== 'object' || typeof (w as EngineWarning).code !== 'string') return [];
    const warning = w as EngineWarning, key = warningKey(warning);
    if (seen.has(key)) return [];
    seen.add(key);
    return [warning];
  });
}

const SETTING_NOTES: Record<string, string[]> = {
  acceleration_capped: ['machine_max_acceleration_extruding', 'machine_max_acceleration_travel'],
  jerk_capped: ['machine_max_jerk_x', 'machine_max_jerk_y'],
  jerk_low: [],
  sublayer_walls_skipped: [],
  junction_deviation_capped: ['machine_max_junction_deviation'],
};
const chosen = (s: State, key: string) => s.objects.some((o) => o.settings[key] !== undefined) || (['process', 'machine'] as const).some((type) => {
  const layers = selectionValues(s, type).layers[key];
  return layers?.record !== undefined || layers?.project !== undefined;
});
export function stockSetting(s: State, w: EngineWarning): boolean {
  const option = w.code === 'sublayer_walls_skipped' ? 'nonplanar_sublayer_walls' : String(w.params?.option ?? ''), related = w.code === 'settings_warning' && option === 'precise_outer_wall' ? ['wall_sequence'] : SETTING_NOTES[w.code];
  return !!option && !!related && ![option, ...related].some((key) => chosen(s, key));
}
