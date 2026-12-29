import type { Config } from './api/types';
import { preferenceJson, savePreferences } from './saved-preferences';
import { installedVariant, valueAt } from './multinozzle/config';
import { calibrationTarget, effectiveLayerHeight, slotNozzle } from './profiles/context';
import { slotFilaments } from './profiles/slots';
import { effectiveConfig, type State } from './state/store';

export type CalibrationTest = 'temperature' | 'max-flowrate' | 'pressure-advance' | 'flow-ratio' | 'retraction';
export interface CalibrationRun {
  test: CalibrationTest; kind: string; params: Record<string, string>; at: number;
  filament: string; printer: string; extruder: number; nozzle: number; volume?: string;
  flowRatio: number; flowReference: number; firstLayer: number; layerHeight: number; bedDepth: number;
}
export type CalibrationReading =
  | { label: string; options: { value: string; label: string }[] }
  | { label: string; unit: string; min: number; max: number };

const TESTS: Record<string, CalibrationTest> = {
  'temp-tower': 'temperature', 'max-volumetric-speed': 'max-flowrate', 'flow-rate': 'flow-ratio', retraction: 'retraction',
  'pa-tower': 'pressure-advance', 'pa-line': 'pressure-advance', 'pa-pattern': 'pressure-advance',
};
export const CALIBRATION_NAMES: Record<CalibrationTest, string> = {
  temperature: 'Temperature', 'max-flowrate': 'Max flowrate', 'pressure-advance': 'Pressure advance', 'flow-ratio': 'Flow ratio', retraction: 'Retraction',
};
export const CALIBRATION_SETTINGS: Record<CalibrationTest, string> = {
  temperature: 'nozzle_temperature', 'max-flowrate': 'filament_max_volumetric_speed', 'pressure-advance': 'pressure_advance',
  'flow-ratio': 'filament_flow_ratio', retraction: 'filament_retraction_length',
};

const CHIPS: Record<string, number[]> = {
  'classic-1': [20, 15, 10, 5, 0, -5, -10, -15, -20],
  'classic-2': [0, -1, -2, -3, -4, -5, -6, -7, -8, -9],
  'yolo-1': [0.05, 0.04, 0.03, 0.02, 0.01, 0, -0.01, -0.02, -0.03, -0.04, -0.05],
  'yolo-2': [0.035, 0.03, 0.025, 0.02, 0.015, 0.01, 0.005, 0, -0.005, -0.01, -0.015, -0.02, -0.025, -0.03, -0.035, -0.04],
};
const PA_TOWER_HEIGHT = 60, RETRACTION_TOWER_HEIGHT = 80.4, SPEED_TOWER_HEIGHT = 280, TEMPERATURE_STEP = 5;

const round = (v: number, digits: number) => Number(v.toFixed(digits));
const range = (run: CalibrationRun) => ({ start: Number(run.params.start), end: Number(run.params.end), step: Number(run.params.step) });
const bandCount = (start: number, end: number, step: number) => Math.round(Math.fround(Math.abs(end - start) / step)) + 1;

function towerHeight(run: CalibrationRun): number {
  const { start, end, step } = range(run);
  return round(run.kind === 'pa-tower' ? Math.min(Math.ceil((end - start) / step) + 1, PA_TOWER_HEIGHT)
    : run.kind === 'retraction' ? Math.min(1.4 + (end - start) / step, RETRACTION_TOWER_HEIGHT)
    : Math.min((end - start + 1) / step, SPEED_TOWER_HEIGHT), 2);
}
function layerTops(run: CalibrationRun, height: number): number[] {
  const tops = [run.firstLayer];
  while (tops[tops.length - 1] + run.layerHeight / 2 < height - 1e-6) tops.push(tops[tops.length - 1] + run.layerHeight);
  return tops;
}
function layerAt(tops: number[], z: number): number {
  const i = tops.findIndex((top) => z <= top + 1e-6);
  return i < 0 ? tops.length - 1 : i;
}
function paLineCount(run: CalibrationRun): number {
  const { start, end, step } = range(run), count = Math.ceil((end - start) / step) + 1;
  return run.kind === 'pa-line' ? Math.min(count, Math.trunc((run.bedDepth - 10) / 3.5)) : count;
}

export function calibrationReading(run: CalibrationRun): CalibrationReading {
  const { start, end, step } = range(run);
  if (run.kind === 'temp-tower') return { label: 'Best block', options: Array.from({ length: bandCount(start, end, TEMPERATURE_STEP) }, (_, i) => {
    const t = String(Math.trunc(start - i * TEMPERATURE_STEP));
    return { value: t, label: `${t} ℃` };
  }) };
  if (run.kind === 'flow-rate') return { label: 'Best block', options: (CHIPS[`${run.params.type}-${run.params.pass}`] ?? []).map((n) => ({ value: String(n), label: n > 0 ? `+${n}` : String(n) })) };
  if (run.kind === 'pa-line' && run.params.print_numbers === '0') return { label: 'Best line', unit: '', min: 1, max: paLineCount(run) };
  if (run.kind === 'pa-line' || run.kind === 'pa-pattern') return { label: 'Best PA', unit: '', min: start, max: round(start + (paLineCount(run) - 1) * step, 4) };
  return { label: run.kind === 'max-volumetric-speed' ? 'Last good height' : 'Best height', unit: 'mm', min: 0, max: towerHeight(run) };
}

export function calibrationValue(run: CalibrationRun, text: string): number | null {
  const reading = calibrationReading(run), entered = text.trim() === '' ? Number.NaN : Number(text);
  if (!Number.isFinite(entered)) return null;
  if (!('options' in reading) && (entered < reading.min || entered > reading.max)) return null;
  const { start, end, step } = range(run);
  switch (run.kind) {
    case 'temp-tower': return entered;
    case 'flow-rate': return round(run.params.type === 'yolo' ? run.flowRatio * (run.flowReference + entered) / run.flowReference : run.flowRatio * (1 + entered / 100), 4);
    case 'pa-line':
      if (run.params.print_numbers !== '0') return round(entered, 4);
      return Number.isInteger(entered) ? round(start + (entered - 1) * step, 4) : null;
    case 'pa-pattern': return round(entered, 4);
    case 'pa-tower': {
      const tops = layerTops(run, towerHeight(run)), layer = layerAt(tops, entered), bands = bandCount(start, end, step);
      if (layer <= 1) return round(start, 4);
      return round(start + Math.min(bands - 1, Math.trunc(Math.fround(Math.fround(layer / (tops.length - 1)) * bands))) * step, 4);
    }
    case 'retraction': {
      const tops = layerTops(run, towerHeight(run));
      return round(start + Math.floor(Math.max(0, tops[layerAt(tops, entered)] - 0.4)) * step, 3);
    }
    case 'max-volumetric-speed': return round(start + entered * step, 2);
    default: return null;
  }
}

const first = (config: Config, key: string) => Number([config[key]].flat()[0]);
function bedDepth(area: Config[string] | undefined): number {
  const ys = (Array.isArray(area) ? area : String(area ?? '').split(',')).map((p) => Number(String(p).split('x')[1])).filter(Number.isFinite);
  return ys.length ? (Math.max(...ys) - Math.min(...ys)) / (ys.length > 4 ? 1.41421 : 1) : 0;
}
export const filamentVariant = (s: State, config: Config, printer: string, extruder: number) =>
  installedVariant(config, 'filament', s.records.printers.find((p) => p.id === printer)?.nozzles[extruder], extruder);
export function calibrationRun(s: State, kind: string, params: string): CalibrationRun | undefined {
  const test = TESTS[kind], filament = slotFilaments(s)[0];
  if (!test || !filament || !s.printer) return undefined;
  const machine = effectiveConfig(s, 'machine'), nozzle = first(machine, 'nozzle_diameter');
  const extruder = slotNozzle(s, s.printer, 0), filamentValues = effectiveConfig(s, 'filament', 0);
  const retraction = nozzle <= 0.1 ? 0.05 : nozzle <= 0.2 ? 0.1 : 0.2;
  return {
    test, kind, params: Object.fromEntries(params.split(',').filter(Boolean).map((pair) => pair.split('=') as [string, string])), at: Date.now(),
    filament, printer: s.printer, ...calibrationTarget(s, s.printer, extruder),
    flowRatio: Number(valueAt(filamentValues.filament_flow_ratio, filamentVariant(s, filamentValues, s.printer, extruder))) || 1,
    flowReference: first(filamentValues, 'filament_flow_ratio') || 1,
    firstLayer: kind === 'retraction' ? retraction : first(effectiveConfig(s, 'process'), 'initial_layer_print_height') || 0.2,
    layerHeight: kind === 'retraction' ? retraction : effectiveLayerHeight(s),
    bedDepth: bedDepth(machine.printable_area),
  };
}

export type CalibrationSave = `save:${CalibrationTest}`;
export const isCalibrationSave = (which: string | null): which is CalibrationSave => !!which?.startsWith('save:');
export const CALIBRATION_RUNS = 'orca.calibration_runs';
type SavedRuns = Partial<Record<CalibrationTest, CalibrationRun>>;
export function rememberCalibration(run: CalibrationRun) {
  savePreferences({ [CALIBRATION_RUNS]: JSON.parse(JSON.stringify({ ...preferenceJson<SavedRuns>(CALIBRATION_RUNS, {}), [run.test]: run })) });
}
export function calibrationRuns(s: State): CalibrationRun[] {
  const saved = preferenceJson<SavedRuns>(CALIBRATION_RUNS, {});
  const live = (list: { id: string; archived?: unknown }[], id: string) => list.some((r) => r.id === id && !r.archived);
  return (Object.keys(CALIBRATION_NAMES) as CalibrationTest[]).flatMap((test) => {
    const run = saved[test];
    return run && live(s.records.filaments, run.filament) && live(s.records.printers, run.printer) ? [run] : [];
  });
}
export const latestCalibration = (s: State) => calibrationRuns(s).sort((a, b) => b.at - a.at)[0] as CalibrationRun | undefined;
