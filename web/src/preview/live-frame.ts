import { MoveType } from './format';
import { PreviewData } from './data';
import type { ViewType } from './colors';

export interface LiveFrame { kind: 'layer' | 'seams'; z: number; support: boolean; data: PreviewData; zs: Float32Array }

const LAYER = 1, WITH_SUPPORT = 1;
export const KEPT_ROLES = 1 << 12 | 1 << 13 | 1 << 17 | 1 << 18, SUPPORT_ROLES = 1 << 14 | 1 << 15 | 1 << 16;
export const LIVE_VIEWS = new Set<ViewType>(['feature', 'height', 'width']);

function reader(text: string) {
  const raw = atob(text);
  let at = 0;
  const byte = () => raw.charCodeAt(at++);
  const number = () => {
    let value = 0, scale = 1;
    for (;;) {
      const b = byte();
      if (Number.isNaN(b)) throw new Error('short live frame');
      value += (b & 0x7f) * scale;
      if (b < 0x80) return value;
      scale *= 128;
    }
  };
  const difference = () => { const v = number(); return v % 2 ? -(v + 1) / 2 : v / 2; };
  return { byte, number, difference };
}

function dataOf(pos: number[], type: number[], role: number[], width: number[], height: number[]): PreviewData {
  const n = type.length, d = new PreviewData();
  d.onHeader({ moveCount: n, stateCount: 1, layerCount: 0, headerSize: 0, moveStride: 0, stateStride: 0, layerStride: 0, metaBytes: 0, block: 0, transfer: 0, extended: false },
    { fan: new Float32Array(1), temp: new Float32Array(1), pa: new Float32Array(1), accel: new Float32Array(1), jerk: new Float32Array(1), printZ: new Float32Array(1),
      label: new Int32Array(1), shell: new Uint8Array([0xff]), band: new Int8Array(1), patch: new Int16Array(1) }, 0);
  d.pos.set(pos); d.type.set(type); d.role.set(role); d.width.set(width); d.height.set(height);
  d.loaded = n;
  d.done = true;
  return d;
}

export function decodeFrame(text: string): LiveFrame {
  const r = reader(text), kind = r.byte(), flags = r.byte();
  const pos = [0, 0, 0], type: number[] = [MoveType.Noop], role = [0], width = [0], height = [0];
  let x = 0, y = 0, z = 0;
  if (kind === LAYER) {
    const top = r.number() / 1000, paths = r.number();
    for (let p = 0; p < paths; ++p) {
      const own = r.byte(), w = r.number() / 1000, h = r.number() / 1000, points = r.number();
      for (let i = 0; i < points; ++i) {
        x += r.difference(); y += r.difference(); z += r.difference();
        pos.push(x / 1000, y / 1000, z / 1000);
        type.push(i ? MoveType.Extrude : MoveType.Travel); role.push(own); width.push(w); height.push(h);
      }
    }
    return { kind: 'layer', z: top, support: (flags & WITH_SUPPORT) !== 0, data: dataOf(pos, type, role, width, height), zs: new Float32Array() };
  }
  const seams = Array.from({ length: r.number() }, () => [x += r.difference(), y += r.difference(), z += r.difference(), r.number(), r.number()]).sort((a, b) => a[2] - b[2]);
  for (const s of seams) {
    pos.push(s[0] / 1000, s[1] / 1000, s[2] / 1000);
    type.push(MoveType.Seam); role.push(0); width.push(s[3] / 1000); height.push(s[4] / 1000);
  }
  const data = dataOf(pos, type, role, width, height);
  data.optionIds = seams.map((_, i) => i + 1);
  return { kind: 'seams', z: 0, support: false, data, zs: Float32Array.from(seams, (s) => s[2] / 1000) };
}

export function seamSpan(frame: LiveFrame, low: number, high: number): [number, number] {
  const upTo = (z: number) => {
    let lo = 0, hi = frame.zs.length;
    while (lo < hi) { const mid = (lo + hi) >> 1; if (frame.zs[mid] <= z) lo = mid + 1; else hi = mid; }
    return lo;
  };
  return [upTo(low - 1e-3) + 1, upTo(high + 1e-3) + 1];
}

let shown: LiveFrame | null = null, focus: number | null = null;
let present: () => void = () => {};
const publish = (next: LiveFrame | null) => { if (next !== shown) { shown = next; present(); } };
export function showLiveFrame(text: string) {
  try { publish(decodeFrame(text)); } catch { publish(null); }
}
export const clearLiveFrame = () => publish(null);
export const liveFrame = () => shown;
export const onLiveFrame = (f: () => void) => { present = f; };
export const setLiveFocus = (z: number | null) => { focus = z; };
export const liveFocus = () => focus;
