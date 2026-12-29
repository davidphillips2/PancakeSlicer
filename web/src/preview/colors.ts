import { MoveType, type RangeStat } from './format';
import type { PreviewData } from './data';

export type RGB = [number, number, number];

export const ROLE_COLORS: RGB[] = [
  [230, 179, 179],
  [255, 230, 77],
  [255, 125, 56],
  [31, 31, 255],
  [176, 48, 41],
  [150, 84, 204],
  [240, 64, 64],
  [102, 92, 199],
  [255, 140, 105],
  [77, 128, 186],
  [128, 180, 226],
  [255, 255, 255],
  [0, 135, 110],
  [0, 59, 110],
  [0, 255, 0],
  [0, 128, 0],
  [0, 64, 0],
  [179, 227, 171],
  [94, 209, 148],
  [128, 128, 128],
];

export const OPTION_COLORS = {
  travel: [56, 72, 155] as RGB,
  wipe: [255, 255, 0] as RGB,
  retract: [205, 34, 214] as RGB,
  unretract: [73, 173, 207] as RGB,
  seam: [230, 230, 230] as RGB,
  toolChange: [193, 190, 99] as RGB,
  colorChange: [218, 148, 139] as RGB,
  pausePrint: [82, 240, 131] as RGB,
  customGCode: [226, 210, 67] as RGB,
};

export const DUMMY_COLOR: RGB = [64, 64, 64];

export function optionColor(type: number): RGB {
  switch (type) {
    case MoveType.Travel: return OPTION_COLORS.travel;
    case MoveType.Wipe: return OPTION_COLORS.wipe;
    case MoveType.Retract: return OPTION_COLORS.retract;
    case MoveType.Unretract: return OPTION_COLORS.unretract;
    case MoveType.Seam: return OPTION_COLORS.seam;
    case MoveType.ToolChange: return OPTION_COLORS.toolChange;
    case MoveType.ColorChange: return OPTION_COLORS.colorChange;
    case MoveType.PausePrint: return OPTION_COLORS.pausePrint;
    case MoveType.CustomGCode: return OPTION_COLORS.customGCode;
    default: return DUMMY_COLOR;
  }
}

export const RANGE_PALETTE: RGB[] = [
  [11, 44, 122], [19, 89, 133], [28, 136, 145], [4, 214, 15], [170, 242, 0], [252, 249, 3],
  [245, 206, 10], [227, 136, 32], [209, 104, 48], [194, 82, 60], [148, 38, 22],
];

const PAL_R = new Float32Array(RANGE_PALETTE.map((c) => c[0]));
const PAL_G = new Float32Array(RANGE_PALETTE.map((c) => c[1]));
const PAL_B = new Float32Array(RANGE_PALETTE.map((c) => c[2]));
const MAX_PAL = RANGE_PALETTE.length - 1;

export const NONPLANAR_PLANAR_COLOR: RGB = [140, 140, 140];
const NONPLANAR_PALETTE: RGB[] = [[230, 159, 0], [86, 180, 233], [0, 158, 115], [240, 228, 66], [0, 114, 178], [213, 94, 0], [204, 121, 167]];
export const NONPLANAR_HUES = NONPLANAR_PALETTE.length;
export function nonplanarIndexColor(index: number): RGB {
  return index < 0 ? [230, 230, 230] : NONPLANAR_PALETTE[index % NONPLANAR_PALETTE.length];
}

const packRGB = (col: RGB) => (col[0] | (col[1] << 8) | (col[2] << 16) | 0xff000000) >>> 0;

const DUMMY_PACKED = packRGB(DUMMY_COLOR);
const TRAVEL_PACKED = packRGB(OPTION_COLORS.travel);
const NONPLANAR_PLANAR_PACKED = packRGB(NONPLANAR_PLANAR_COLOR);
const ROLE_PACKED = new Uint32Array(256).fill(DUMMY_PACKED);
for (let i = 0; i < ROLE_COLORS.length; ++i) ROLE_PACKED[i] = packRGB(ROLE_COLORS[i]);
const OPTION_PACKED = new Uint32Array(16).fill(DUMMY_PACKED);
for (let t = 0; t < 16; ++t) OPTION_PACKED[t] = packRGB(optionColor(t));
const NONPLANAR_PACKED = new Uint32Array(NONPLANAR_PALETTE.map(packRGB));
const NONPLANAR_NEG_PACKED = packRGB([230, 230, 230]);

export class ColorRange {
  min = Infinity;
  max = -Infinity;
  count = 0;
  private lut: Uint32Array | null = null;
  private lutMin = NaN;
  private lutMax = NaN;
  constructor(public log = false) {}
  update(v: number) {
    v = Math.fround(v);
    if (v !== this.min && v !== this.max) ++this.count;
    if (v < this.min) this.min = v;
    if (v > this.max) this.max = v;
  }
  mergeStat(s: RangeStat) {
    if (!(s.max >= s.min)) return;
    if (!(this.max >= this.min)) {
      this.min = s.min;
      this.max = s.max;
      this.count = s.count;
      return;
    }
    const extra = (s.min !== this.min && s.min !== this.max ? 1 : 0) + (s.max !== this.min && s.max !== this.max && s.max !== s.min ? 1 : 0);
    this.count = Math.max(this.count, s.count, this.count + extra);
    if (s.min < this.min) this.min = s.min;
    if (s.max > this.max) this.max = s.max;
  }
  private step() {
    if (this.log) return this.min !== 0 ? Math.log(this.max / this.min) / MAX_PAL : 0;
    return (this.max - this.min) / MAX_PAL;
  }
  colorAt(value: number): RGB {
    const p = this.packedAt(value);
    return [p & 255, (p >> 8) & 255, (p >> 16) & 255];
  }
  packedAt(value: number): number {
    const f = Math.fround;
    const min = this.min, max = this.max;
    let v = value < min ? min : value > max ? max : value;
    v = f(v);
    const step = f(this.step());
    let t = 0;
    if (step > 0) t = this.log ? (min !== 0 ? f(f(Math.log(f(v / min))) / step) : 0) : f(f(v - min) / step);
    let lo = Math.trunc(t);
    if (lo < 0) lo = 0; else if (lo > MAX_PAL) lo = MAX_PAL;
    const hi = lo < MAX_PAL ? lo + 1 : MAX_PAL;
    let u = f(t - lo);
    if (u < 0) u = 0; else if (u > 1) u = 1;
    const w = f(1 - u);
    const r = Math.trunc(f(f(w * PAL_R[lo]) + f(u * PAL_R[hi])));
    const g = Math.trunc(f(f(w * PAL_G[lo]) + f(u * PAL_G[hi])));
    const b = Math.trunc(f(f(w * PAL_B[lo]) + f(u * PAL_B[hi])));
    return (r | (g << 8) | (b << 16) | 0xff000000) >>> 0;
  }
  getLut(): { lut: Uint32Array; min: number; invSpan: number } {
    const N = 2048;
    const min = this.min, max = this.max;
    if (!this.lut || this.lutMin !== min || this.lutMax !== max) {
      const lut = (this.lut = new Uint32Array(N));
      const span = max - min;
      if (!(span > 0) || !Number.isFinite(span)) {
        lut.fill(this.packedAt(min));
      } else {
        const scale = span / (N - 1);
        for (let i = 0; i < N; ++i) lut[i] = this.packedAt(min + i * scale);
      }
      this.lutMin = min;
      this.lutMax = max;
    }
    const span = max - min;
    return { lut: this.lut, min, invSpan: span > 0 && Number.isFinite(span) ? (N - 1) / span : 0 };
  }
  values(): number[] {
    if (!(this.max >= this.min)) return [];
    if (this.count <= 1) return [this.min];
    if (this.count === 2) return [this.min, this.max];
    const s = this.step();
    return RANGE_PALETTE.map((_, i) => (this.log ? Math.exp(Math.log(this.min) + i * s) : this.min + i * s));
  }
}

export function roundToBin(value: number): number {
  if (value >= 0.095) return Math.floor(value * 100 + 0.5) / 100;
  if (value >= 0.0095) return Math.floor(value * 1000 + 0.5) / 1000;
  if (value >= 0.00095) return Math.floor(value * 10000 + 0.5) / 10000;
  if (value >= 0.000095) return Math.floor(value * 100000 + 0.5) / 100000;
  return Math.floor(value * 1000000 + 0.5) / 1000000;
}

export type ViewType =
  | 'feature' | 'filament' | 'speed' | 'height' | 'width' | 'flow' | 'layer_time' | 'layer_time_log'
  | 'fan' | 'temperature' | 'acceleration' | 'jerk' | 'pressure_advance' | 'nonplanar'
  | 'actual_speed' | 'actual_flow' | 'clearance' | 'visible_lines' | 'physics';

export const EXTENDED_VIEWS = new Set<ViewType>(['actual_speed', 'actual_flow', 'clearance']);

export const VIEW_TYPES: { key: ViewType; label: string }[] = [
  { key: 'feature', label: 'Line type' },
  { key: 'filament', label: 'Filament' },
  { key: 'speed', label: 'Speed' },
  { key: 'actual_speed', label: 'Actual speed' },
  { key: 'acceleration', label: 'Acceleration' },
  { key: 'jerk', label: 'Jerk' },
  { key: 'clearance', label: 'Clearance' },
  { key: 'nonplanar', label: 'Non-planar' },
  { key: 'height', label: 'Layer height' },
  { key: 'width', label: 'Line width' },
  { key: 'flow', label: 'Flow' },
  { key: 'actual_flow', label: 'Actual flow' },
  { key: 'layer_time', label: 'Layer time' },
  { key: 'layer_time_log', label: 'Layer time (log)' },
  { key: 'fan', label: 'Fan speed' },
  { key: 'temperature', label: 'Temperature' },
  { key: 'pressure_advance', label: 'Pressure advance' },
  { key: 'visible_lines', label: 'Visible lines' },
  { key: 'physics', label: 'Physics sim' },
];

export const LINE_CHANGES: { label: string; upTo: number; color: RGB }[] = [
  { label: '0–10', upTo: 0.1, color: RANGE_PALETTE[0] },
  { label: '10–30', upTo: 0.3, color: RANGE_PALETTE[2] },
  { label: '30–60', upTo: 0.6, color: RANGE_PALETTE[5] },
  { label: '60–100', upTo: 1, color: RANGE_PALETTE[7] },
  { label: '100+', upTo: Infinity, color: RANGE_PALETTE[10] },
];

export type NonplanarColor = 'shell' | 'band' | 'patch' | 'bead_height' | 'slope' | 'curved';
export const CURVED_COLOR: RGB = [22, 179, 160];
const CURVED_PACKED = packRGB(CURVED_COLOR);
export const NONPLANAR_COLORS: { key: NonplanarColor; label: string }[] = [
  { key: 'shell', label: 'Shell' },
  { key: 'band', label: 'Band' },
  { key: 'patch', label: 'Patch' },
  { key: 'bead_height', label: 'Bead height' },
  { key: 'slope', label: 'Slope' },
];

export interface Visibility {
  travel: boolean;
  wipe: boolean;
  retract: boolean;
  unretract: boolean;
  seam: boolean;
  hiddenRoles: Set<number>;
}

const MAPPED_ROLES = [6, 8];

export function drawMasks(v: Visibility, surface = false): { roleMask: number; typeMask: number; optionMask: number } {
  let roleMask = 0;
  for (let r = 0; r < 20; ++r) if (!v.hiddenRoles.has(r) && !(surface && MAPPED_ROLES.includes(r))) roleMask |= 1 << r;
  let typeMask = 1 << MoveType.Extrude;
  if (v.travel) typeMask |= 1 << MoveType.Travel;
  if (v.wipe) typeMask |= 1 << MoveType.Wipe;
  let optionMask = 0;
  if (v.retract) optionMask |= 1 << MoveType.Retract;
  if (v.unretract) optionMask |= 1 << MoveType.Unretract;
  if (v.seam) optionMask |= 1 << MoveType.Seam;
  return { roleMask, typeMask, optionMask };
}

export interface Ranges {
  height: ColorRange;
  width: ColorRange;
  speed: ColorRange;
  actualSpeed: ColorRange;
  actualFlow: ColorRange;
  fan: ColorRange;
  temperature: ColorRange;
  flow: ColorRange;
  acceleration: ColorRange;
  jerk: ColorRange;
  pa: ColorRange;
  layerTime: ColorRange;
  layerTimeLog: ColorRange;
  shell: ColorRange;
  beadHeight: ColorRange;
  slope: ColorRange;
}

export function computeRanges(d: PreviewData, vis: Visibility): Ranges {
  const b = d.rangeBuckets;
  const custom = !vis.hiddenRoles.has(18);
  const r: Ranges = {
    height: new ColorRange(), width: new ColorRange(), speed: new ColorRange(), actualSpeed: new ColorRange(), actualFlow: new ColorRange(), fan: new ColorRange(),
    temperature: new ColorRange(), flow: new ColorRange(), acceleration: new ColorRange(), jerk: new ColorRange(), pa: new ColorRange(),
    layerTime: new ColorRange(), layerTimeLog: new ColorRange(true), shell: new ColorRange(),
    beadHeight: new ColorRange(), slope: new ColorRange(),
  };
  r.height.mergeStat(b.height);
  r.width.mergeStat(b.widthMain);
  r.flow.mergeStat(b.flowMain);
  r.actualFlow.mergeStat(b.actualFlowMain);
  if (custom) {
    r.width.mergeStat(b.widthCustom);
    r.flow.mergeStat(b.flowCustom);
    r.actualFlow.mergeStat(b.actualFlowCustom);
  }
  r.fan.mergeStat(b.fan);
  r.temperature.mergeStat(b.temperature);
  r.shell.mergeStat(b.shell);
  r.beadHeight.mergeStat(b.beadHeight);
  r.pa.mergeStat(b.pa);
  r.speed.mergeStat(b.speedExt);
  r.actualSpeed.mergeStat(b.actualSpeedExt);
  r.acceleration.mergeStat(b.accelExt);
  r.jerk.mergeStat(b.jerkExt);
  if (vis.travel) {
    r.speed.mergeStat(b.speedTravel);
    r.actualSpeed.mergeStat(b.actualSpeedTravel);
    r.acceleration.mergeStat(b.accelTravel);
    r.jerk.mergeStat(b.jerkTravel);
  }
  if (vis.wipe) {
    r.speed.mergeStat(b.speedWipe);
    r.actualSpeed.mergeStat(b.actualSpeedWipe);
    r.acceleration.mergeStat(b.accelWipe);
    r.jerk.mergeStat(b.jerkWipe);
  }
  if (d.slope && d.states) {
    const st = d.states, sl = d.slope, ty = d.type, sa = d.state;
    for (let i = 1; i < d.loaded; ++i) {
      if ((ty[i] & 0x7f) === MoveType.Extrude && st.shell[sa[i]] !== 0xff) r.slope.update(Math.round(sl[i]));
    }
  }
  for (const lt of d.layerTimes) {
    r.layerTime.update(lt);
    r.layerTimeLog.update(lt);
  }
  return r;
}

export interface PhysicsColors {
  key: string;
  values: Float32Array;
  lo: number;
  hi: number;
  map: 'turbo' | 'inferno';
  travel: boolean;
}

const TURBO: RGB[] = [[48, 18, 59], [70, 107, 227], [41, 187, 236], [49, 241, 152], [164, 252, 60], [237, 208, 58], [251, 128, 34], [213, 49, 6], [122, 4, 3]];
const INFERNO: RGB[] = [[0, 0, 4], [40, 11, 84], [101, 21, 110], [159, 42, 99], [212, 72, 66], [245, 125, 21], [250, 193, 39], [252, 255, 164]];
const lut = (stops: RGB[]) => {
  const out = new Uint32Array(256);
  for (let i = 0; i < 256; ++i) {
    const t = (i / 255) * (stops.length - 1), k = Math.min(stops.length - 2, Math.floor(t)), u = t - k;
    const c = [0, 1, 2].map((j) => Math.round(stops[k][j] * (1 - u) + stops[k + 1][j] * u));
    out[i] = c[0] | (c[1] << 8) | (c[2] << 16) | 0xff000000;
  }
  return out;
};
export const PHYSICS_LUT = { turbo: lut(TURBO), inferno: lut(INFERNO) };
export const physicsColor = (map: 'turbo' | 'inferno', t: number): RGB => {
  const p = PHYSICS_LUT[map][Math.max(0, Math.min(255, Math.round(t * 255)))];
  return [p & 255, (p >> 8) & 255, (p >> 16) & 255];
};
export const PHYSICS_IDLE: RGB = [150, 150, 150];
const PHYSICS_IDLE_PACKED = packRGB(PHYSICS_IDLE);

export interface ColorContext {
  physics?: PhysicsColors;
  view: ViewType;
  nonplanar: NonplanarColor;
  ranges: Ranges;
  extruderColors: RGB[];
  colorPrintColors: RGB[];
  clearance?: { margin: number; floor: number };
}

export function colorKey(c: ColorContext): string | null {
  const r = c.ranges;
  if (c.view === 'layer_time' || c.view === 'layer_time_log' || c.view === 'filament' || c.view === 'visible_lines' || (c.view === 'nonplanar' && c.nonplanar === 'slope')) return null;
  if (c.view === 'feature') return 'feature';
  const range: ColorRange | undefined = c.view === 'nonplanar'
    ? (c.nonplanar === 'bead_height' ? r.beadHeight : r.shell)
    : ({ height: r.height, width: r.width, speed: r.speed, actual_speed: r.actualSpeed, actual_flow: r.actualFlow, acceleration: r.acceleration,
      jerk: r.jerk, fan: r.fan, temperature: r.temperature, pressure_advance: r.pa, flow: r.flow } as Partial<Record<ViewType, ColorRange>>)[c.view];
  return JSON.stringify([c.view, c.nonplanar, range?.min, range?.max, c.clearance, c.view === 'physics' ? c.physics?.key ?? null : null]);
}

export function clearanceColor(clearance: number, margin: number, floor: number): RGB {
  if (Number.isNaN(clearance)) return [128, 128, 128];
  const red: RGB = [220, 55, 45], amber: RGB = [245, 180, 45], green: RGB = [35, 175, 100];
  if (clearance <= 0) return red;
  floor = Math.max(floor, 0.001);
  if (clearance >= floor) return green;
  margin = Math.min(Math.max(margin, 0.001), floor);
  const low = clearance < margin;
  const a = low ? red : amber, b = low ? amber : green;
  const t = low ? clearance / margin : (clearance - margin) / (floor - margin);
  return [0, 1, 2].map((k) => Math.trunc(a[k] + Math.fround(t) * (b[k] - a[k]))) as RGB;
}

export function hexToRgb(h: string | undefined): RGB {
  const m = /^#?([0-9a-f]{6})/i.exec(h ?? '');
  if (!m) return [242, 117, 78];
  const n = parseInt(m[1], 16);
  return [(n >> 16) & 255, (n >> 8) & 255, n & 255];
}

export function mergeRanges(a: Ranges, b: Ranges): Ranges {
  const out = {} as Record<keyof Ranges, ColorRange>;
  for (const k of Object.keys(a) as (keyof Ranges)[]) {
    const x = a[k], y = b[k], r = new ColorRange(x.log);
    r.min = Math.min(x.min, y.min);
    r.max = Math.max(x.max, y.max);
    r.count = Math.max(x.count, y.count, x.min === y.min && x.max === y.max ? 0 : 2);
    out[k] = r;
  }
  return out;
}

export function colorVertices(d: PreviewData, c: ColorContext, out: Uint8Array, from: number, to: number, outOffset = from) {
  const s = d.states!;
  const { ranges: r, view } = c;
  const words = new Uint32Array(out.buffer, out.byteOffset, out.length >> 2);
  const ty = d.type, roleArr = d.role, stArr = d.state;
  const base = outOffset - from;

  if (view === 'feature') {
    for (let i = from; i < to; ++i) {
      const t = ty[i] & 0x7f;
      words[base + i] = t === MoveType.Extrude ? ROLE_PACKED[roleArr[i]] : OPTION_PACKED[t];
    }
    return;
  }

  if (view === 'physics') {
    const ph = c.physics;
    if (!ph) {
      for (let i = from; i < to; ++i) {
        const t = ty[i] & 0x7f;
        words[base + i] = t === MoveType.Noop ? DUMMY_PACKED : (t === MoveType.Travel || t === MoveType.Wipe || (t >= MoveType.Retract && t <= MoveType.CustomGCode)) ? OPTION_PACKED[t] : PHYSICS_IDLE_PACKED;
      }
      return;
    }
    const vals = ph.values, lo = ph.lo, span = ph.hi - lo, inv = span > 0 ? 255 / span : 0;
    const lut = PHYSICS_LUT[ph.map], travelMode = ph.travel;
    for (let i = from; i < to; ++i) {
      const t = ty[i] & 0x7f;
      if (t === MoveType.Noop) { words[base + i] = DUMMY_PACKED; continue; }
      const extr = t === MoveType.Extrude, travel = t === MoveType.Travel;
      if (!(extr || (travel && travelMode)) || (extr && travelMode)) {
        words[base + i] = travel || t === MoveType.Wipe || (t >= MoveType.Retract && t <= MoveType.CustomGCode) ? OPTION_PACKED[t] : PHYSICS_IDLE_PACKED;
        continue;
      }
      if (travel && !(vals[i] > 0.02)) { words[base + i] = TRAVEL_PACKED; continue; }
      const u = inv > 0 ? (vals[i] - lo) * inv : 0;
      words[base + i] = lut[u <= 0 ? 0 : u >= 255 ? 255 : u | 0];
    }
    return;
  }

  if (view === 'speed' || view === 'actual_speed') {
    const arr = view === 'speed' ? d.feed : d.actual;
    const has = arr.length > 0;
    const { lut, min, invSpan } = (view === 'speed' ? r.speed : r.actualSpeed).getLut();
    const maxI = lut.length - 1;
    const def = lut[0];
    for (let i = from; i < to; ++i) {
      const t = ty[i] & 0x7f;
      if (t >= MoveType.Travel) {
        if (!has || invSpan === 0) { words[base + i] = def; continue; }
        let idx = ((arr[i] - min) * invSpan + 0.5) | 0;
        if (idx < 0) idx = 0; else if (idx > maxI) idx = maxI;
        words[base + i] = lut[idx];
      } else words[base + i] = OPTION_PACKED[t];
    }
    return;
  }

  if (view === 'height' || view === 'width') {
    const arr = view === 'height' ? d.height : d.width;
    const { lut, min, invSpan } = (view === 'height' ? r.height : r.width).getLut();
    const maxI = lut.length - 1;
    const def = lut[0];
    for (let i = from; i < to; ++i) {
      const t = ty[i] & 0x7f;
      if (t === MoveType.Extrude) {
        if (invSpan === 0) { words[base + i] = def; continue; }
        let idx = ((arr[i] - min) * invSpan + 0.5) | 0;
        if (idx < 0) idx = 0; else if (idx > maxI) idx = maxI;
        words[base + i] = lut[idx];
      } else words[base + i] = OPTION_PACKED[t];
    }
    return;
  }

  if (view === 'flow' || view === 'actual_flow') {
    const mm3 = d.mm3, spd = view === 'flow' ? d.feed : d.actual;
    const has = spd.length > 0;
    const { lut, min, invSpan } = (view === 'flow' ? r.flow : r.actualFlow).getLut();
    const maxI = lut.length - 1;
    const def = lut[0];
    for (let i = from; i < to; ++i) {
      const t = ty[i] & 0x7f;
      if (t === MoveType.Extrude) {
        if (!has || invSpan === 0) { words[base + i] = def; continue; }
        let idx = ((mm3[i] * spd[i] - min) * invSpan + 0.5) | 0;
        if (idx < 0) idx = 0; else if (idx > maxI) idx = maxI;
        words[base + i] = lut[idx];
      } else words[base + i] = OPTION_PACKED[t];
    }
    return;
  }

  if (view === 'acceleration' || view === 'jerk' || view === 'fan' || view === 'temperature' || view === 'pressure_advance') {
    const allMove = view === 'acceleration' || view === 'jerk';
    const src = view === 'acceleration' ? s.accel : view === 'jerk' ? s.jerk : view === 'fan' ? s.fan : view === 'temperature' ? s.temp : s.pa;
    const range = view === 'acceleration' ? r.acceleration : view === 'jerk' ? r.jerk : view === 'fan' ? r.fan : view === 'temperature' ? r.temperature : r.pa;
    const stateColors = new Uint32Array(src.length);
    for (let k = 0; k < src.length; ++k) stateColors[k] = range.packedAt(src[k]);
    if (allMove) {
      for (let i = from; i < to; ++i) {
        const t = ty[i] & 0x7f;
        words[base + i] = t >= MoveType.Travel ? stateColors[stArr[i]] : OPTION_PACKED[t];
      }
    } else {
      for (let i = from; i < to; ++i) {
        const t = ty[i] & 0x7f;
        words[base + i] = t === MoveType.Extrude ? stateColors[stArr[i]] : OPTION_PACKED[t];
      }
    }
    return;
  }

  if (view === 'layer_time' || view === 'layer_time_log') {
    const range = view === 'layer_time' ? r.layerTime : r.layerTimeLog;
    const layers = d.layers, nLayers = layers.length, nLay = d.layerTimes.length;
    const layColors = new Uint32Array(Math.max(1, nLay));
    for (let k = 0; k < nLay; ++k) layColors[k] = range.packedAt(d.layerTimes[k] ?? 0);
    const def = range.packedAt(0);
    let lay = d.layerAt(from);
    let layEnd = lay + 1 < nLayers ? layers[lay + 1].first : Infinity;
    let layCol = lay < nLay ? layColors[lay] : def;
    for (let i = from; i < to; ++i) {
      if (i >= layEnd) {
        while (lay + 1 < nLayers && i >= layers[lay + 1].first) ++lay;
        layEnd = lay + 1 < nLayers ? layers[lay + 1].first : Infinity;
        layCol = lay < nLay ? layColors[lay] : def;
      }
      const t = ty[i] & 0x7f;
      words[base + i] = t === MoveType.Extrude ? layCol : OPTION_PACKED[t];
    }
    return;
  }

  if (view === 'filament') {
    const palSrc = c.colorPrintColors.length ? c.colorPrintColors : c.extruderColors;
    const pal = new Uint32Array(Math.max(1, palSrc.length));
    for (let k = 0; k < palSrc.length; ++k) pal[k] = packRGB(palSrc[k]);
    if (!palSrc.length) pal[0] = DUMMY_PACKED;
    const cpArr = d.cp, hasCp = cpArr.length > 0, cpOpt = d.colorPrintOptionLayers;
    const hasOpt = cpOpt.size > 0, palLen = pal.length;
    const layers = d.layers, nLayers = layers.length;
    let lay = hasOpt ? d.layerAt(from) : 0;
    let layEnd = hasOpt && lay + 1 < nLayers ? layers[lay + 1].first : Infinity;
    let optLay = hasOpt && cpOpt.has(lay);
    for (let i = from; i < to; ++i) {
      if (i >= layEnd) {
        while (lay + 1 < nLayers && i >= layers[lay + 1].first) ++lay;
        layEnd = lay + 1 < nLayers ? layers[lay + 1].first : Infinity;
        optLay = cpOpt.has(lay);
      }
      const t = ty[i] & 0x7f;
      if (t === MoveType.Extrude || t === MoveType.Travel) {
        words[base + i] = optLay ? DUMMY_PACKED : pal[hasCp ? cpArr[i] % palLen : 0];
      } else words[base + i] = OPTION_PACKED[t];
    }
    return;
  }

  if (view === 'clearance') {
    const sc = c.clearance ?? { margin: 0.3, floor: 1 };
    const clr = d.clearance, has = clr.length > 0;
    const nanPacked = packRGB([128, 128, 128]);
    const redPacked = packRGB([220, 55, 45]);
    const greenPacked = packRGB([35, 175, 100]);
    const floor = Math.max(sc.floor, 0.001);
    const margin = Math.min(Math.max(sc.margin, 0.001), floor);
    const invM = 1 / margin, invF = 1 / Math.max(floor - margin, 1e-6);
    for (let i = from; i < to; ++i) {
      const t = ty[i] & 0x7f;
      if (t >= MoveType.Travel) {
        if (!has) { words[base + i] = nanPacked; continue; }
        const v = clr[i];
        if (Number.isNaN(v)) words[base + i] = nanPacked;
        else if (v <= 0) words[base + i] = redPacked;
        else if (v >= floor) words[base + i] = greenPacked;
        else if (v < margin) {
          const u = Math.fround(v * invM);
          words[base + i] = (Math.trunc(220 + u * 25) | (Math.trunc(55 + u * 125) << 8) | (45 << 16) | 0xff000000) >>> 0;
        } else {
          const u = Math.fround((v - margin) * invF);
          words[base + i] = (Math.trunc(245 - u * 210) | (Math.trunc(180 - u * 5) << 8) | (Math.trunc(45 + u * 55) << 16) | 0xff000000) >>> 0;
        }
      } else words[base + i] = OPTION_PACKED[t];
    }
    return;
  }

  if (view === 'visible_lines') {
    const change = d.visibleLines?.change;
    const lineColors = LINE_CHANGES.map((b) => packRGB(b.color));
    for (let i = from; i < to; ++i) {
      const t = ty[i] & 0x7f;
      if (t !== MoveType.Extrude) { words[base + i] = OPTION_PACKED[t]; continue; }
      const v = change ? change[i] : NaN;
      const k = Number.isNaN(v) ? -1 : LINE_CHANGES.findIndex((b) => v < b.upTo);
      words[base + i] = k < 0 ? NONPLANAR_PLANAR_PACKED : lineColors[k];
    }
    return;
  }

  if (view === 'nonplanar') {
    const np = c.nonplanar;
    if (np === 'bead_height' || np === 'slope') {
      const src = np === 'bead_height' ? d.height : d.slope;
      const { lut, min, invSpan } = (np === 'bead_height' ? r.beadHeight : r.slope).getLut();
      const maxI = lut.length - 1, def = lut[0];
      for (let i = from; i < to; ++i) {
        const t = ty[i] & 0x7f;
        if (t === MoveType.Extrude) {
          if (s.shell[stArr[i]] === 0xff) { words[base + i] = NONPLANAR_PLANAR_PACKED; continue; }
          if (!src || invSpan === 0) { words[base + i] = def; continue; }
          let idx = ((src[i] - min) * invSpan + 0.5) | 0;
          if (idx < 0) idx = 0; else if (idx > maxI) idx = maxI;
          words[base + i] = lut[idx];
        } else words[base + i] = t === MoveType.Travel ? TRAVEL_PACKED : OPTION_PACKED[t];
      }
      return;
    }
    const nSt = s.shell.length;
    const stCol = new Uint32Array(nSt);
    for (let k = 0; k < nSt; ++k) {
      if (s.shell[k] === 0xff) stCol[k] = NONPLANAR_PLANAR_PACKED;
      else if (np === 'curved') stCol[k] = CURVED_PACKED;
      else if (np === 'band') stCol[k] = s.band[k] < 0 ? NONPLANAR_NEG_PACKED : NONPLANAR_PACKED[s.band[k] % NONPLANAR_HUES];
      else if (np === 'patch') stCol[k] = s.patch[k] < 0 ? NONPLANAR_NEG_PACKED : NONPLANAR_PACKED[s.patch[k] % NONPLANAR_HUES];
      else stCol[k] = r.shell.packedAt(s.shell[k]);
    }
    for (let i = from; i < to; ++i) {
      const t = ty[i] & 0x7f;
      words[base + i] = t === MoveType.Extrude ? stCol[stArr[i]] : OPTION_PACKED[t];
    }
    return;
  }

  for (let i = from; i < to; ++i) words[base + i] = DUMMY_PACKED;
}
