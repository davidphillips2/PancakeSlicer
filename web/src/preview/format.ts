export const MAGIC = 'ORCAMV01';
export const TRANSFER_MAGIC = 'ORCAMT02';
export const PACKED_MAGIC = 'ORCAMP01';
export const PACKED2_MAGIC = 'ORCAMP02';
export const TRANSFER_FORM = 'mp2';

export const CHUNK = 16384;
export const transferBlockSize = (k: number) => CHUNK >> Math.max(0, 4 - k);
export const BLOCK = 16384;
export const CUM_TIME_STRIDE = 1024;

export const MoveType = {
  Noop: 0, Retract: 1, Unretract: 2, Seam: 3, ToolChange: 4, ColorChange: 5, PausePrint: 6, CustomGCode: 7,
  Travel: 8, Wipe: 9, Extrude: 10,
} as const;

export const ROLE_NAMES = [
  'None', 'Inner wall', 'Outer wall', 'Overhang wall', 'Sparse infill', 'Internal solid infill', 'Top surface',
  'Bottom surface', 'Ironing', 'Bridge', 'Internal bridge', 'Gap infill', 'Skirt', 'Brim', 'Support',
  'Support interface', 'Support transition', 'Prime tower', 'Custom', 'Multiple',
];
export const ROLE_COUNT = ROLE_NAMES.length;

export interface PrintStatistics {
  total_used_filament_mm: number;
  total_extruded_volume_mm3: number;
  total_weight_g: number;
  total_cost: number;
  total_wipe_tower_filament_mm: number;
  total_toolchanges: number;
  per_extruder: { extruder_id: number; used_filament_mm: number; used_filament_g: number }[];
}

export function readStatistics(value: unknown): PrintStatistics | undefined {
  if (!value || typeof value !== 'object') return undefined;
  const s = value as Record<string, unknown>;
  const nonnegative = (v: unknown): v is number => typeof v === 'number' && Number.isFinite(v) && v >= 0;
  if (!['total_used_filament_mm', 'total_extruded_volume_mm3', 'total_weight_g', 'total_cost',
    'total_wipe_tower_filament_mm', 'total_toolchanges'].every((k) => nonnegative(s[k])) ||
    !Number.isSafeInteger(s.total_toolchanges) || !Array.isArray(s.per_extruder)) return undefined;
  const ids = new Set<number>();
  for (const e of s.per_extruder) {
    if (!e || !Number.isInteger(e.extruder_id) || e.extruder_id < 0 || e.extruder_id > 255 ||
      ids.has(e.extruder_id) || !nonnegative(e.used_filament_mm) || !nonnegative(e.used_filament_g)) return undefined;
    ids.add(e.extruder_id);
  }
  return value as PrintStatistics;
}

export interface StreamMeta {
  statistics?: PrintStatistics;
  extruder_colors?: string[];
  color_print_colors?: string[];
  filament_names?: string[];
  estimated_times?: { time: number | null; prepare_time: number | null }[];
  belt_tilt_angle?: number | null;
  machine_frame_transform_active?: boolean;
  [k: string]: unknown;
}

export interface Header {
  moveCount: number;
  stateCount: number;
  layerCount: number;
  headerSize: number;
  moveStride: number;
  stateStride: number;
  layerStride: number;
  metaBytes: number;
  block: number;
  transfer: 0 | 1 | 2 | 3;
  mode?: number;
  extended: boolean;
  oriented?: boolean;
  tableRotary?: boolean;
  tableAC?: boolean;
}

export interface States {
  fan: Float32Array;
  temp: Float32Array;
  pa: Float32Array;
  accel: Float32Array;
  jerk: Float32Array;
  printZ: Float32Array;
  label: Int32Array;
  shell: Uint8Array;
  band: Int8Array;
  patch: Int16Array;
}

export type StateArray = Uint8Array | Uint16Array | Uint32Array;

export interface RangeStat {
  min: number;
  max: number;
  count: number;
}

export interface RangeBuckets {
  height: RangeStat;
  widthMain: RangeStat;
  widthCustom: RangeStat;
  flowMain: RangeStat;
  flowCustom: RangeStat;
  actualFlowMain: RangeStat;
  actualFlowCustom: RangeStat;
  fan: RangeStat;
  temperature: RangeStat;
  shell: RangeStat;
  beadHeight: RangeStat;
  pa: RangeStat;
  speedExt: RangeStat;
  speedTravel: RangeStat;
  speedWipe: RangeStat;
  actualSpeedExt: RangeStat;
  actualSpeedTravel: RangeStat;
  actualSpeedWipe: RangeStat;
  accelExt: RangeStat;
  accelTravel: RangeStat;
  accelWipe: RangeStat;
  jerkExt: RangeStat;
  jerkTravel: RangeStat;
  jerkWipe: RangeStat;
}

export interface LayerRun {
  id: number;
  shell: number;
  first: number;
  z: number;
  extZ: number;
  hasExtZ: boolean;
  time: number;
  colorPrintOpt: boolean;
}

export interface LabelStat {
  label: number;
  timeS: number;
  mmByExtruder: number[];
  box: [number, number, number, number];
}

export interface ChunkStats {
  roleTime: Float64Array;
  roleFilament: Float64Array;
  roleFilamentByExtruder: (Float64Array | undefined)[];
  travelTime: number;
  postPrintTravelTime: number;
  hasPrint: boolean;
  labelStats: LabelStat[];
  filamentMm: number[];
  bboxMin: [number, number, number];
  bboxMax: [number, number, number];
  optionIds: Uint32Array;
  retractIds: Uint32Array;
  retractDe: Float32Array;
  layerRuns: LayerRun[];
  ranges: RangeBuckets;
  hasClearance: boolean;
  hasExtruder: boolean;
  hasCp: boolean;
  totalTime: number;
}

export interface MoveChunk {
  buffer: ArrayBuffer;
  start: number;
  count: number;
  pos: Float32Array;
  type: Uint8Array;
  role: Uint8Array;
  extruder: Uint8Array;
  cp: Uint8Array;
  de: Float32Array;
  orientation: Float32Array;
  actual: Float32Array;
  clearance: Float32Array;
  feed: Float32Array;
  width: Float32Array;
  height: Float32Array;
  mm3: Float32Array;
  time: Float32Array;
  state: StateArray;
  gcode: Uint32Array;
  layer: Uint32Array;
}

export function chunkBytes(count: number, extended: boolean, oriented: boolean, stateCount: number): number {
  const stateBytes = stateCount <= 256 ? 1 : stateCount <= 65536 ? 2 : 4;
  return count * (40 + (oriented ? 12 : 0) + (extended ? 8 : 0) + stateBytes);
}

export function chunkOn(
  buffer: ArrayBuffer,
  start: number,
  count: number,
  extended: boolean,
  oriented: boolean,
  stateCount: number,
  de: Float32Array,
  layer: Uint32Array,
): MoveChunk {
  let at = 0;
  const take = (bytes: number) => (at += bytes) - bytes;
  const f32 = (n: number) => new Float32Array(buffer, take(n * 4), n);
  const u32 = (n: number) => new Uint32Array(buffer, take(n * 4), n);
  const ext = extended ? count : 0;
  const pos = f32(count * 3);
  const feed = f32(count);
  const width = f32(count);
  const height = f32(count);
  const mm3 = f32(count);
  const time = f32(count);
  const gcode = u32(count);
  const orientation = f32(oriented ? count * 3 : 0);
  const actual = f32(ext);
  const clearance = f32(ext);
  let state: StateArray;
  if (stateCount > 65536) state = u32(count);
  else if (stateCount > 256) state = new Uint16Array(buffer, take(count * 2), count);
  else state = new Uint8Array(buffer, take(count), count);
  const u8 = () => new Uint8Array(buffer, take(count), count);
  return {
    buffer, start, count, pos, feed, width, height, mm3, time, gcode,
    orientation, actual, clearance, state,
    type: u8(), role: u8(), extruder: u8(), cp: u8(),
    de, layer,
  };
}

export interface LayerRec {
  id: number;
  first: number;
  z: number;
}

export function readHeader(dv: DataView): Header {
  let magic = '';
  for (let i = 0; i < 8; ++i) magic += String.fromCharCode(dv.getUint8(i));
  if (magic !== MAGIC && magic !== TRANSFER_MAGIC && magic !== PACKED_MAGIC && magic !== PACKED2_MAGIC) throw new Error(`invalid toolpath stream header (${JSON.stringify(magic)})`);
  if (dv.getUint32(24, true) !== 1) throw new Error(`unrecognized measurement units (${dv.getUint32(24, true)})`);
  const u64 = (o: number) => {
    const v = dv.getBigUint64(o, true);
    if (v > BigInt(Number.MAX_SAFE_INTEGER)) throw new Error('item count is out of range');
    return Number(v);
  };
  const isPacked = magic === PACKED_MAGIC || magic === PACKED2_MAGIC;
  const h: Header = {
    headerSize: dv.getUint32(8, true),
    moveStride: dv.getUint32(12, true),
    stateStride: dv.getUint32(16, true),
    layerStride: dv.getUint32(20, true),
    moveCount: u64(32),
    stateCount: dv.getUint32(40, true),
    layerCount: dv.getUint32(44, true),
    metaBytes: u64(48),
    block: magic === MAGIC ? 0 : isPacked ? dv.getUint32(56, true) : u64(56),
    mode: isPacked ? dv.getUint32(60, true) : undefined,
    transfer: magic === PACKED2_MAGIC ? 3 : magic === PACKED_MAGIC ? 2 : magic === TRANSFER_MAGIC ? 1 : 0,
    extended: (dv.getUint32(28, true) & 1) !== 0,
    oriented: (dv.getUint32(28, true) & 0x10000) !== 0,
    tableRotary: (dv.getUint32(28, true) & 0x20000) !== 0,
    tableAC: (dv.getUint32(28, true) & 0x40000) !== 0,
  };
  if (h.headerSize < 64 || h.moveStride < (h.extended ? 60 : 52) + (h.oriented ? 16 : 0) || h.stateStride < 32 || h.layerStride < 16) throw new Error('invalid data layout in toolpath stream');
  if (h.block && (h.block !== CHUNK || h.moveStride % 4)) throw new Error(`unrecognized toolpath block format (${h.block} moves, stride ${h.moveStride})`);
  return h;
}

export const allocStates = (n: number): States => ({
  fan: new Float32Array(n), temp: new Float32Array(n), pa: new Float32Array(n), accel: new Float32Array(n),
  jerk: new Float32Array(n), printZ: new Float32Array(n), label: new Int32Array(n), shell: new Uint8Array(n),
  band: new Int8Array(n), patch: new Int16Array(n),
});

export function allocStateArray(n: number, stateCount: number): StateArray {
  return stateCount <= 256 ? new Uint8Array(n) : stateCount <= 65536 ? new Uint16Array(n) : new Uint32Array(n);
}

const STATE_KEYS = Object.keys(allocStates(0)) as (keyof States)[];

export const sliceStates = (s: States, from: number, to: number) =>
  Object.fromEntries(STATE_KEYS.map((k) => [k, s[k].slice(from, to)])) as unknown as States;

export function putStates(s: States, part: States, at: number) {
  for (const k of STATE_KEYS) s[k].set(part[k], at);
}

export function readStates(dv: DataView, offset: number, h: Header): States {
  const n = h.stateCount;
  const s = allocStates(n);
  for (let i = 0, o = offset; i < n; ++i, o += h.stateStride) {
    s.fan[i] = dv.getFloat32(o, true);
    s.temp[i] = dv.getFloat32(o + 4, true);
    s.pa[i] = dv.getFloat32(o + 8, true);
    s.accel[i] = dv.getFloat32(o + 12, true);
    s.jerk[i] = dv.getFloat32(o + 16, true);
    s.printZ[i] = dv.getFloat32(o + 20, true);
    s.label[i] = dv.getInt32(o + 24, true);
    s.shell[i] = dv.getUint8(o + 28);
    s.band[i] = dv.getInt8(o + 29);
    s.patch[i] = dv.getInt16(o + 30, true);
  }
  return s;
}


export function shortTime(t: number): string {
  let d = Math.floor(t / 86400), h = Math.floor((t % 86400) / 3600), m = Math.floor((t % 3600) / 60);
  const sec = Math.floor(t % 60);
  if (d + h > 0 && sec >= 30 && ++m === 60) {
    m = 0;
    if (++h === 24) (h = 0), ++d;
  }
  return d > 0 ? `${d}d${h}h${m}m` : h > 0 ? `${h}h${m}m` : m > 0 ? `${m}m${sec}s` : t >= 1 ? `${sec}s` : t > 0 ? '<1s' : '0s';
}
export const spacedTime = (t: number) => shortTime(t).replace(/(\d)([a-z]+)(?=\d)/g, '$1$2 ');
