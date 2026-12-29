export type MaterialKey = 'PLA' | 'PETG' | 'ABS' | 'ASA' | 'PC' | 'PA' | 'TPU';

export interface Material {
  rho: number;
  cp: number;
  k: number;
  alpha: number;
  tsol: number;
  tm: number;
  E: number;
  nu: number;
  etaRef: number;
  tRef: number;
  tau0: number;
  sigZ: number;
  bed: number;
  hold: number;
  string: number;
  drip: number;
}

export const MATERIALS: Record<MaterialKey, Material> = {
  PLA: { rho: 1240, cp: 1800, k: 0.13, alpha: 68e-6, tsol: 60, tm: 165, E: 3.5e9, nu: 0.36, etaRef: 1500, tRef: 215, tau0: 0.08, sigZ: 32e6, bed: 60, hold: 6.0e6, string: 1, drip: 0.02 },
  PETG: { rho: 1270, cp: 1200, k: 0.2, alpha: 68e-6, tsol: 80, tm: 230, E: 2.1e9, nu: 0.38, etaRef: 2500, tRef: 245, tau0: 0.15, sigZ: 28e6, bed: 80, hold: 6.5e6, string: 2.2, drip: 0.035 },
  ABS: { rho: 1040, cp: 1500, k: 0.17, alpha: 90e-6, tsol: 105, tm: 230, E: 2.2e9, nu: 0.35, etaRef: 2500, tRef: 255, tau0: 0.4, sigZ: 22e6, bed: 100, hold: 2.0e6, string: 0.8, drip: 0.02 },
  ASA: { rho: 1070, cp: 1500, k: 0.17, alpha: 95e-6, tsol: 100, tm: 235, E: 2.0e9, nu: 0.35, etaRef: 2500, tRef: 260, tau0: 0.4, sigZ: 22e6, bed: 100, hold: 2.0e6, string: 0.8, drip: 0.02 },
  PC: { rho: 1200, cp: 1250, k: 0.2, alpha: 68e-6, tsol: 145, tm: 260, E: 2.3e9, nu: 0.37, etaRef: 3500, tRef: 275, tau0: 0.3, sigZ: 35e6, bed: 110, hold: 1.6e6, string: 0.7, drip: 0.015 },
  PA: { rho: 1140, cp: 1700, k: 0.25, alpha: 95e-6, tsol: 130, tm: 220, E: 1.4e9, nu: 0.4, etaRef: 800, tRef: 265, tau0: 0.02, sigZ: 30e6, bed: 80, hold: 1.2e6, string: 1.6, drip: 0.04 },
  TPU: { rho: 1210, cp: 1800, k: 0.19, alpha: 150e-6, tsol: 90, tm: 180, E: 3e7, nu: 0.45, etaRef: 3000, tRef: 225, tau0: 0.03, sigZ: 12e6, bed: 45, hold: 4.0e6, string: 2.5, drip: 0.05 },
};

export type Surface = 'textured' | 'smooth' | 'glass' | 'cool' | 'garolite';
export const SURFACES: { key: Surface; label: string }[] = [
  { key: 'textured', label: 'Textured PEI' }, { key: 'smooth', label: 'Smooth PEI' }, { key: 'glass', label: 'Glass' },
  { key: 'cool', label: 'Cool plate' }, { key: 'garolite', label: 'Garolite' },
];
const GRIP: Record<Surface, Record<MaterialKey, number>> = {
  textured: { PLA: 1, PETG: 1, ABS: 1, ASA: 1, PC: 1, PA: 0.8, TPU: 1 },
  smooth: { PLA: 1.1, PETG: 1.6, ABS: 0.9, ASA: 0.9, PC: 0.8, PA: 0.6, TPU: 1.2 },
  glass: { PLA: 0.6, PETG: 0.9, ABS: 0.45, ASA: 0.45, PC: 0.4, PA: 0.3, TPU: 1 },
  cool: { PLA: 1.2, PETG: 0.8, ABS: 0.4, ASA: 0.4, PC: 0.3, PA: 0.3, TPU: 1 },
  garolite: { PLA: 0.5, PETG: 0.6, ABS: 0.6, ASA: 0.6, PC: 0.7, PA: 1.6, TPU: 0.8 },
};
export function surfaceOf(plate: string | undefined): Surface {
  const p = (plate ?? '').toLowerCase();
  if (p.includes('textured') && !p.includes('cool')) return 'textured';
  if (p.includes('cool') || p.includes('supertack')) return 'cool';
  if (p.includes('glass')) return 'glass';
  if (p.includes('garolite') || p.includes('g10')) return 'garolite';
  return 'smooth';
}

export function materialOf(type: string | undefined): MaterialKey {
  const t = (type ?? '').toUpperCase();
  if (t.includes('PETG') || t.includes('PCTG') || t.includes('PET')) return 'PETG';
  if (t.includes('ASA')) return 'ASA';
  if (t.includes('ABS')) return 'ABS';
  if (t.includes('PC')) return 'PC';
  if (t.includes('PA') || t.includes('NYLON')) return 'PA';
  if (t.includes('TPU') || t.includes('TPE')) return 'TPU';
  return 'PLA';
}

export interface SimEnv {
  material: MaterialKey;
  nozzle: number | null;
  bed: number;
  chamber: number;
  draft: number;
  draftFrom: number;
  draftTemp: number;
  maxFlow: number;
  retract: number;
  brim: number;
  shield: boolean;
  surface: Surface;
  partFan: number;
  aux: number;
  auxFrom: number;
  circ: number;
  exhaust: number;
  room: number;
  kin: 'corexy' | 'slinger';
  accel: number;
  scv: number;
}

export const ENV_DEFAULTS = { partFan: 1, aux: 0, auxFrom: 180, circ: 0, exhaust: 0, room: 22, kin: 'corexy' as const, accel: 5000, scv: 5 };

export interface SimMods {
  outerSpeed?: number;
  speedScale?: number;
  flowCap?: number;
  minLayerTime?: number;
  fanMin?: number;
  fanScale?: number;
  fanLayers?: [number, number];
  nozzleDelta?: number;
  retractAdd?: number;
}

export interface SimInput {
  n: number;
  pos: Float32Array;
  type: Uint8Array;
  role: Uint8Array;
  feed: Float32Array;
  width: Float32Array;
  height: Float32Array;
  mm3: Float32Array;
  time: Float32Array;
  de: Float32Array;
  layer: Uint32Array;
  state: Uint32Array;
  fan: Float32Array;
  temp: Float32Array;
  pa: Float32Array;
  accel?: Float32Array;
  timed?: boolean;
  actual: Float32Array | null;
}

export interface SimStats {
  ms: number;
  voxels: number;
  steps: number;
  dx: number;
  dz: number;
  samples: number;
  peakSub: number;
  hotShare: number;
  maxWarp: number;
  holdRatio: number;
  warpX: number;
  warpY: number;
  warpOnsetZ: number;
  maxSag: number;
  sagX: number;
  sagY: number;
  sagZ: number;
  glossJump: number;
  glossJumpZ: number;
  maxString: number;
  stringCount: number;
  printTime: number;
  maxCurl: number;
  curlZ: number;
  collideZ: number;
  collisions: number;
  minWeld: number;
  crackRisk: number;
  crackZ: number;
  maxLean: number;
  leanZ: number;
  tipZ: number;
  tipMargin: number;
  maxFoot: number;
  starve: number;
  starveShare: number;
  bulge: number;
  bbox: [number, number, number, number, number, number];
}

export interface Timeline {
  frameT: Float32Array;
  frameOff: Int32Array;
  frameData: Uint8Array;
  tCum: Float32Array;
  vox: Int32Array;
  tExit: Float32Array;
  tEq: Float32Array;
  tau: Float32Array;
  ckT: Float32Array;
  ckW: Float32Array;
  ckC: Uint8Array;
  colM: Int32Array;
  ncol: number;
}

export interface SimResult {
  thermal: Float32Array;
  warp: Float32Array;
  sag: Float32Array;
  sheen: Float32Array;
  string: Float32Array;
  curl: Float32Array;
  weld: Float32Array;
  crack: Float32Array;
  flow: Float32Array;
  lean: Float32Array;
  disp: Float32Array;
  exposed: Uint8Array;
  timeline: Timeline | null;
  hotLayers: [number, number] | null;
  sagLayers: [number, number] | null;
  glossLayer: number;
  stats: SimStats;
}

const G = 9.81;
const PHI_MIN = 0.02;
const H_NAT = 6;
const H_RAD = 10;
const H_FAN = 120;
const FIL_AREA = Math.PI * 0.875 * 0.875;

export function prepareMoves(inp: SimInput, env: SimEnv, mods: SimMods) {
  const n = inp.n;
  const time = Float32Array.from(inp.time);
  const feed = Float32Array.from(inp.feed);
  const fan = new Float32Array(n);
  const temp = new Float32Array(n);
  const mat = MATERIALS[env.material];
  for (let i = 0; i < n; ++i) {
    const s = inp.state[i];
    let f = inp.fan[s] ?? 0;
    if (mods.fanScale !== undefined) f *= mods.fanScale;
    if (mods.fanMin !== undefined && (!mods.fanLayers || (inp.layer[i] >= mods.fanLayers[0] && inp.layer[i] <= mods.fanLayers[1]))) f = Math.max(f, mods.fanMin);
    fan[i] = f;
    const t0 = inp.temp[s] > 100 ? inp.temp[s] : mat.tRef;
    temp[i] = (env.nozzle ?? t0) + (mods.nozzleDelta ?? 0);
  }
  if (mods.outerSpeed) {
    for (let i = 1; i < n; ++i) {
      if ((inp.type[i] & 0x7f) !== 10 || (inp.role[i] !== 2 && inp.role[i] !== 3) || feed[i] <= 0) continue;
      const f = mods.outerSpeed;
      time[i] *= feed[i] / f;
      feed[i] = f;
    }
  }
  if (mods.speedScale && mods.speedScale !== 1) {
    for (let i = 1; i < n; ++i) {
      if ((inp.type[i] & 0x7f) !== 10 || feed[i] <= 0) continue;
      time[i] /= mods.speedScale;
      feed[i] *= mods.speedScale;
    }
  }
  if (mods.flowCap) {
    for (let i = 1; i < n; ++i) {
      if ((inp.type[i] & 0x7f) !== 10 || !(inp.mm3[i] > 0) || feed[i] <= 0) continue;
      const f = mods.flowCap / inp.mm3[i];
      if (f >= feed[i]) continue;
      time[i] *= feed[i] / f;
      feed[i] = f;
    }
  }
  const vpk = Float32Array.from(feed), vend = new Float32Array(n);
  const planned = !!inp.timed;
  {
    const L = new Float32Array(n), ux = new Float32Array(n), uy = new Float32Array(n), uz = new Float32Array(n), vj = new Float32Array(n), vs = new Float32Array(n), A = new Float32Array(n);
    const pos = inp.pos;
    for (let i = 1; i < n; ++i) {
      const ty = inp.type[i] & 0x7f;
      if (ty < 8 || feed[i] <= 0) continue;
      const dx = pos[i * 3] - pos[i * 3 - 3], dy = pos[i * 3 + 1] - pos[i * 3 - 2], dz = pos[i * 3 + 2] - pos[i * 3 - 1];
      const l = Math.sqrt(dx * dx + dy * dy + dz * dz);
      if (!(l > 1e-6)) continue;
      L[i] = l; ux[i] = dx / l; uy[i] = dy / l; uz[i] = dz / l;
      const sa = inp.accel ? inp.accel[inp.state[i]] : 0;
      A[i] = sa > 0 ? sa : env.accel;
    }
    for (let i = 1; i < n; ++i) {
      if (!L[i]) continue;
      const a = A[i], p = i - 1;
      if (!L[p]) { vj[i] = 0; continue; }
      const jd = (env.scv * env.scv * (Math.SQRT2 - 1)) / a;
      const cosT = -(ux[i] * ux[p] + uy[i] * uy[p] + uz[i] * uz[p]);
      if (cosT > 0.999999) { vj[i] = 0; continue; }
      if (cosT < -0.999999) { vj[i] = Math.min(feed[i], feed[p]); continue; }
      const sh = Math.sqrt(0.5 * (1 - cosT));
      vj[i] = Math.min(feed[i], feed[p], Math.sqrt((a * jd * sh) / (1 - sh)));
    }
    for (let i = 1; i < n; ++i) {
      if (!L[i]) continue;
      const p = i - 1;
      const prevEnd = L[p] ? Math.sqrt(vs[p] * vs[p] + 2 * A[p] * L[p]) : 0;
      vs[i] = Math.min(vj[i], prevEnd);
    }
    for (let i = n - 1; i >= 1; --i) {
      if (!L[i]) continue;
      const nx = i + 1 < n && L[i + 1] ? vs[i + 1] : 0;
      vend[i] = Math.min(nx, Math.sqrt(vs[i] * vs[i] + 2 * A[i] * L[i]));
      vs[i] = Math.min(vs[i], Math.sqrt(vend[i] * vend[i] + 2 * A[i] * L[i]));
      const a = A[i], v = feed[i], l = L[i];
      const peak = Math.min(v, Math.sqrt((2 * a * l + vs[i] * vs[i] + vend[i] * vend[i]) / 2));
      const da = (peak * peak - vs[i] * vs[i]) / (2 * a), dd = (peak * peak - vend[i] * vend[i]) / (2 * a);
      const tt = (peak - vs[i]) / a + (peak - vend[i]) / a + Math.max(0, l - da - dd) / peak;
      vpk[i] = peak;
      if (!planned && tt > 0) { time[i] = tt; feed[i] = l / tt; }
    }
  }
  if (mods.minLayerTime) {
    const lt = new Map<number, number>();
    for (let i = 1; i < n; ++i) lt.set(inp.layer[i], (lt.get(inp.layer[i]) ?? 0) + time[i]);
    for (let i = 1; i < n; ++i) {
      if ((inp.type[i] & 0x7f) !== 10) continue;
      const total = lt.get(inp.layer[i]) ?? 0;
      if (total <= 0 || total >= mods.minLayerTime) continue;
      const s = mods.minLayerTime / total;
      time[i] *= s;
      feed[i] /= s;
    }
  }
  return { time, feed, fan, temp, vpk, vend };
}

function viscosity(T: number, m: Material): number {
  if (T <= m.tsol) return 1e13;
  const d = T - m.tsol;
  const wlf = 1e12 * Math.pow(10, (-17.44 * d) / (51.6 + d));
  const arr = m.etaRef * Math.exp(-0.035 * (T - m.tRef));
  return wlf > arr ? wlf : arr;
}

const fluidity = new Map<Material, Float64Array>();
function invEta(T: number, m: Material): number {
  let lut = fluidity.get(m);
  if (!lut) {
    lut = new Float64Array(1201);
    for (let i = 0; i <= 1200; ++i) lut[i] = 1 / viscosity(m.tsol + i * 0.25, m);
    fluidity.set(m, lut);
  }
  const x = (T - m.tsol) * 4;
  if (x <= 0) return 0;
  if (x >= 1200) return lut[1200];
  const i = x | 0, f = x - i;
  return lut[i] * (1 - f) + lut[i + 1] * f;
}

function fluidInt(tStart: number, tEq: number, tau: number, soak: number, m: Material, N: number): number {
  let J = 0;
  if (tStart <= m.tsol) return 0;
  const tEnd = Math.max(m.tsol, tEq + 0.5);
  if (tEnd < tStart) {
    const u0 = Math.log(tStart - tEq), u1 = Math.log(tEnd - tEq), du = (u0 - u1) / N;
    let s = 0;
    for (let j = 0; j <= N; ++j) s += (j === 0 || j === N ? 0.5 : 1) * invEta(tEq + Math.exp(u1 + j * du), m);
    J += tau * s * du;
  }
  if (tEq + 0.5 > m.tsol) J += soak * invEta(tEq + 0.5, m);
  return J;
}

function compliance(tExit: number, tEq: number, tau: number, soak: number, m: Material): number {
  return 1 / m.E + fluidInt(tExit, tEq, tau, soak, m, 10);
}

export function simulate(inp: SimInput, env: SimEnv, mods: SimMods = {}): SimResult {
  const t0 = performance.now();
  const n = inp.n;
  const mat = MATERIALS[env.material];
  const { time, feed, fan, temp, vpk, vend } = prepareMoves(inp, env, mods);
  const pos = inp.pos, type = inp.type;
  const thermal = new Float32Array(n), warp = new Float32Array(n), sag = new Float32Array(n), sheen = new Float32Array(n), string = new Float32Array(n);
  const curl = new Float32Array(n), weld = new Float32Array(n), crack = new Float32Array(n), flow = new Float32Array(n), lean = new Float32Array(n), disp = new Float32Array(n * 3);
  const exposed = new Uint8Array(n);

  let bx0 = Infinity, by0 = Infinity, bx1 = -Infinity, by1 = -Infinity, bz1 = 0, ttot = 0, vmat = 0;
  const hs: number[] = [];
  for (let i = 1; i < n; ++i) {
    ttot += time[i];
    if ((type[i] & 0x7f) !== 10) continue;
    const x = pos[i * 3], y = pos[i * 3 + 1], z = pos[i * 3 + 2];
    if (!(z > 0)) continue;
    const px = pos[i * 3 - 3], py = pos[i * 3 - 2];
    bx0 = Math.min(bx0, x, px); bx1 = Math.max(bx1, x, px); by0 = Math.min(by0, y, py); by1 = Math.max(by1, y, py); bz1 = Math.max(bz1, z);
    if (hs.length < 4000 && inp.height[i] > 0) hs.push(inp.height[i]);
    vmat += inp.mm3[i] * Math.hypot(x - px, y - py, z - pos[i * 3 - 1]);
  }
  const emptyStats: SimStats = {
    ms: 0, voxels: 0, steps: 0, dx: 0, dz: 0, samples: 0, peakSub: 0, hotShare: 0, maxWarp: 0, holdRatio: 0, warpX: 0, warpY: 0, warpOnsetZ: -1,
    maxSag: 0, sagX: 0, sagY: 0, sagZ: 0, glossJump: 0, glossJumpZ: 0, maxString: 0, stringCount: 0, printTime: ttot,
    maxCurl: 0, curlZ: 0, collideZ: -1, collisions: 0, minWeld: 1, crackRisk: 0, crackZ: 0, maxLean: 0, leanZ: 0, tipZ: -1, tipMargin: Infinity,
    maxFoot: 0, starve: 0, starveShare: 0, bulge: 0, bbox: [0, 0, 0, 0, 0, 0],
  };
  if (!(bx1 > bx0)) return { thermal, warp, sag, sheen, string, curl, weld, crack, flow, lean, disp, exposed, hotLayers: null, sagLayers: null, glossLayer: -1, stats: emptyStats, timeline: null };
  hs.sort((a, b) => a - b);
  const hL = hs.length ? hs[hs.length >> 1] : 0.2;

  const margin = 3 + Math.max(env.brim, env.shield ? 11 : 0);
  const scale = Math.max(1, Math.cbrt(vmat / (0.6 * 80000 * hL)));
  const dx = Math.max(scale, Math.sqrt(((bx1 - bx0 + 2 * margin) * (by1 - by0 + 2 * margin)) / 40000));
  const dz = hL * Math.max(1, Math.round(scale));
  const nx = Math.ceil((bx1 - bx0 + 2 * margin) / dx) + 2, ny = Math.ceil((by1 - by0 + 2 * margin) / dx) + 2;
  const nz = Math.ceil(bz1 / dz) + 4;
  const nxy = nx * ny;
  const x0 = bx0 - margin - dx, y0 = by0 - margin - dx;

  const rhoc = mat.rho * mat.cp * 1e-9;
  const kmm = mat.k * 1e-3;
  const circ = env.circ ?? 0, partFan = env.partFan ?? 1, aux = env.aux ?? 0;
  const tCh = env.chamber - (env.exhaust ?? 0) * Math.max(0, env.chamber - (env.room ?? 22)) * 0.6;
  const strat = env.chamber > (env.room ?? 22) + 3 ? (1 - circ) * 0.04 : 0;
  const tAirAt = (z: number) => tCh + (env.bed - tCh) * 0.25 * Math.exp(-z / 6) * (1 - 0.7 * circ) + strat * z;
  const hBase = H_NAT + 10 * circ;
  const hAux = aux > 0 ? 27 * Math.sqrt(3 * aux) : 0;
  const avx = Math.cos(((env.auxFrom ?? 180) * Math.PI) / 180), avy = Math.sin(((env.auxFrom ?? 180) * Math.PI) / 180);
  const AUXF = [1.4 * avx, -1.4 * avx, 1.4 * avy, -1.4 * avy, 0.3, 0.6].map((f) => Math.max(0.25, f) * hAux);
  const sling = env.kin === 'slinger';
  const SLF = [0.3, 0.3, 1, 1, 0.3, 0.5];
  const vx = Math.cos((env.draftFrom * Math.PI) / 180), vy = Math.sin((env.draftFrom * Math.PI) / 180);
  const draftOn = env.draft > 0;
  const hDraft = draftOn ? 27 * Math.sqrt(env.draft) : 0;
  const gap = 8, sx0 = bx0 - gap, sx1 = bx1 + gap, sy0 = by0 - gap, sy1 = by1 + gap;
  const ring = (ix: number, iy: number) => {
    if (!env.shield) return false;
    const x = x0 + (ix + 0.5) * dx, y = y0 + (iy + 0.5) * dx, t = dx * 0.75;
    const inX = x >= sx0 - t && x <= sx1 + t, inY = y >= sy0 - t && y <= sy1 + t;
    return (inX && inY) && (Math.abs(x - sx0) < t || Math.abs(x - sx1) < t || Math.abs(y - sy0) < t || Math.abs(y - sy1) < t);
  };
  const grip = GRIP[env.surface ?? 'textured'][env.material];

  let vcap = 1 << 15;
  let KX = new Int32Array(vcap), KY = new Int32Array(vcap), KZ = new Int32Array(vcap), COL = new Int32Array(vcap);
  let T = new Float32Array(vcap), PHI = new Float32Array(vcap), GI = new Float32Array(vcap), TI = new Float32Array(vcap), TR = new Float32Array(vcap);
  let WS = new Float32Array(vcap), WN = new Float32Array(vcap), EPSZ = new Float32Array(vcap);
  let LOCK = new Float32Array(vcap), EPS = new Float32Array(vcap), SHADE = new Float32Array(vcap), TOPF = new Float32Array(vcap), FROZ = new Uint8Array(vcap), NB = new Int32Array(vcap * 6), LAY = new Int32Array(vcap);
  let nv = 0;
  let LNEXT = new Int32Array(vcap);
  const LHEAD = new Int32Array(nz).fill(-1);
  let hcap = 1 << 16, hkeys = new Float64Array(hcap).fill(-1), hvals = new Int32Array(hcap);
  const hslot = (key: number, keys: Float64Array, size: number) => {
    let h = (Math.imul((key % 2147483647) | 0, -1640531535) >>> 0) & (size - 1);
    while (keys[h] !== -1 && keys[h] !== key) h = (h + 1) & (size - 1);
    return h;
  };
  const find = (ix: number, iy: number, iz: number) => {
    if (ix < 0 || iy < 0 || iz < 0 || ix >= nx || iy >= ny || iz >= nz) return -1;
    const key = iz * nxy + iy * nx + ix;
    const h = hslot(key, hkeys, hcap);
    return hkeys[h] === key ? hvals[h] : -1;
  };
  const grow = () => {
    vcap *= 2;
    const gi = (a: Int32Array, m = 1) => { const b = new Int32Array(vcap * m); b.set(a); return b; };
    const gf = (a: Float32Array) => { const b = new Float32Array(vcap); b.set(a); return b; };
    KX = gi(KX); KY = gi(KY); KZ = gi(KZ); COL = gi(COL); NB = gi(NB, 6); LAY = gi(LAY); LNEXT = gi(LNEXT);
    T = gf(T); PHI = gf(PHI); GI = gf(GI); TI = gf(TI); TR = gf(TR); LOCK = gf(LOCK); EPS = gf(EPS); SHADE = gf(SHADE); TOPF = gf(TOPF); WS = gf(WS); WN = gf(WN); EPSZ = gf(EPSZ);
    const f = new Uint8Array(vcap); f.set(FROZ); FROZ = f;
  };
  const rehash = () => {
    const size = hcap * 2, keys = new Float64Array(size).fill(-1), vals = new Int32Array(size);
    for (let h = 0; h < hcap; ++h) if (hkeys[h] !== -1) { const s = hslot(hkeys[h], keys, size); keys[s] = hkeys[h]; vals[s] = hvals[h]; }
    hcap = size; hkeys = keys; hvals = vals;
  };
  const DX = [-1, 1, 0, 0, 0, 0], DY = [0, 0, -1, 1, 0, 0], DZ = [0, 0, 0, 0, -1, 1];
  const add = (ix: number, iy: number, iz: number, t0v: number) => {
    if (nv === vcap) grow();
    if (nv * 2 >= hcap) rehash();
    const a = nv++;
    KX[a] = ix; KY[a] = iy; KZ[a] = iz; COL[a] = iy * nx + ix;
    LNEXT[a] = LHEAD[iz]; LHEAD[iz] = a;
    T[a] = t0v; PHI[a] = 0; GI[a] = 0; TI[a] = t0v; TR[a] = 0; LOCK[a] = 0; EPS[a] = 0; SHADE[a] = 1; TOPF[a] = 1; WS[a] = 0; WN[a] = 0; EPSZ[a] = 0; FROZ[a] = 0; LAY[a] = -1;
    const key = iz * nxy + iy * nx + ix;
    const h = hslot(key, hkeys, hcap);
    hkeys[h] = key; hvals[h] = a;
    for (let d = 0; d < 6; ++d) {
      const b = find(ix + DX[d], iy + DY[d], iz + DZ[d]);
      NB[a * 6 + d] = b;
      if (b >= 0) NB[b * 6 + (d ^ 1)] = a;
    }
    return a;
  };

  const colH = new Float32Array(nxy);
  const bedT = new Float32Array(nxy).fill(env.bed);
  if (draftOn) {
    const drop0 = 0.3 * (env.bed - env.draftTemp) * (hDraft / (hDraft + 60)) * (env.shield ? 0.3 : 1);
    let lead = Infinity;
    for (const [px, py] of [[bx0, by0], [bx1, by0], [bx0, by1], [bx1, by1]]) lead = Math.min(lead, px * vx + py * vy);
    for (let iy = 0; iy < ny; ++iy) for (let ix = 0; ix < nx; ++ix) {
      const xw = Math.max(0, (x0 + (ix + 0.5) * dx) * vx + (y0 + (iy + 0.5) * dx) * vy - lead + 5);
      bedT[iy * nx + ix] = env.bed - drop0 * Math.sqrt(10 / (xw + 10));
    }
  }
  const nb8 = (nxy + 7) >> 3;
  const occ = new Uint8Array(nz * nb8), ext = new Uint8Array(nz * nb8).fill(255);
  const levelDirty = new Uint8Array(nz);
  const queue = new Int32Array(nxy), seen = new Uint8Array(nxy);
  const floodLevel = (k: number) => {
    const base = k * nb8;
    for (let c = 0; c < nxy; ++c) seen[c] = (occ[base + (c >> 3)] >> (c & 7)) & 1 ? 2 : 0;
    let qh = 0, qt = 0;
    const push = (c: number) => { if (seen[c] === 0) { seen[c] = 1; queue[qt++] = c; } };
    for (let ix = 0; ix < nx; ++ix) { push(ix); push((ny - 1) * nx + ix); }
    for (let iy = 0; iy < ny; ++iy) { push(iy * nx); push(iy * nx + nx - 1); }
    while (qh < qt) {
      const c = queue[qh++], ix = c % nx;
      if (ix > 0) push(c - 1);
      if (ix < nx - 1) push(c + 1);
      if (c >= nx) push(c - nx);
      if (c + nx < nxy) push(c + nx);
    }
    for (let b = 0; b < nb8; ++b) {
      let v = 0;
      for (let j = 0; j < 8; ++j) { const c = (b << 3) + j; if (c < nxy && seen[c] === 1) v |= 1 << j; }
      ext[base + b] = v;
    }
  };
  const colW = new Float64Array(nxy), colE = new Float64Array(nxy);
  const cf = 4, ncx = Math.ceil((nx * dx) / cf) + 1, ncy = Math.ceil((ny * dx) / cf) + 1;
  const fanDose = new Float32Array(ncx * ncy), fanMap = new Float32Array(ncx * ncy), fanTmp = new Float32Array(ncx * ncy);
  const ST = new Float64Array(4);
  let hSl = 0;

  let df = 0.5;
  while (((bx1 - bx0 + 2 * margin) / df) * ((by1 - by0 + 2 * margin) / df) > 4e6) df *= 1.25;
  const fx = Math.ceil((bx1 - bx0 + 2 * margin) / df) + 4, fy = Math.ceil((by1 - by0 + 2 * margin) / df) + 4;
  const fx0 = bx0 - margin - 2 * df, fy0 = by0 - margin - 2 * df;
  const zTop = new Float32Array(fx * fy), zPrev = new Float32Array(fx * fy), wTop = new Float32Array(fx * fy), wPrev = new Float32Array(fx * fy), upTop = new Float32Array(fx * fy), upPrev = new Float32Array(fx * fy);
  const stamp = new Int32Array(fx * fy).fill(-1), local = new Int32Array(fx * fy).fill(-1);

  let cap = 1 << 12;
  let cCell = new Int32Array(cap), cJ = new Float32Array(cap), cPhi = new Float32Array(cap), cWb = new Float32Array(cap), cH = new Float32Array(cap), cCnt = new Float32Array(cap), cNs = new Float32Array(cap), cT = new Float32Array(cap), cUb = new Float32Array(cap), cGap = new Float32Array(cap);
  let nCells = 0;
  let sMove = new Int32Array(1 << 14), sCell = new Int32Array(1 << 14), nSamp = 0;
  const growCells = () => {
    cap *= 2;
    const g = <A extends Float32Array | Int32Array>(a: A): A => { const b = new (a.constructor as new (n: number) => A)(cap); b.set(a); return b; };
    cCell = g(cCell); cJ = g(cJ); cPhi = g(cPhi); cWb = g(cWb); cH = g(cH); cCnt = g(cCnt); cNs = g(cNs); cT = g(cT); cUb = g(cUb); cGap = g(cGap);
  };

  const cellC = (a: number) => rhoc * dx * dx * dz * Math.max(PHI[a], 0.05);


  const shadeOf = (a: number) => {
    const k = KZ[a], z = (k + 0.5) * dz, base = k * nb8;
    let px = KX[a] + 0.5, py = KY[a] + 0.5, run = 0, onSurf = true, near = -1, thick = 0, top = 1, hb0 = 0;
    for (let st = 1; st <= 60; ++st) {
      px -= vx; py -= vy;
      const ix = Math.floor(px), iy = Math.floor(py);
      if (ix < 0 || iy < 0 || ix >= nx || iy >= ny) break;
      const c = iy * nx + ix;
      const wall = ((occ[base + (c >> 3)] >> (c & 7)) & 1) === 1 || (ring(ix, iy) && z <= ST[0] + dz);
      if (wall) { if (near < 0) { near = st * dx; hb0 = ring(ix, iy) ? ST[0] : colH[c]; } if (st * dx - near < 3 * dx) thick++; }
      if (onSurf && colH[c] >= z - 2 * dz) run += dx;
      else {
        onSurf = false;
        if (top === 1 && (colH[c] > z + dz || (ring(ix, iy) && z <= ST[0] + dz))) {
          const d = st * dx, hb = Math.max(dz, (ring(ix, iy) ? ST[0] : colH[c]) - z);
          top = 1 - 0.75 * Math.exp(-d / (6 * hb + 5));
        }
      }
      if (near >= 0 && st * dx - near > 3 * dx && !onSurf && top < 1) break;
    }
    TOPF[a] = Math.min(1, Math.sqrt(5 / (run + 2))) * top;
    if (near < 0) return 1;
    const sb = Math.pow(0.15, Math.min(thick, 2));
    return 1 - (1 - sb) * Math.exp(-(near - dx) / (10 + 5 * Math.max(0, hb0 - z)));
  };

  const freezeLock = (a: number) => {
    if (KZ[a] === 0) return 0;
    const c = COL[a];
    if (colW[c] > 0) return colE[c] / colW[c];
    let s = 0, w = 0;
    for (let d = 0; d < 4; ++d) {
      const o = d === 0 ? c - 1 : d === 1 ? c + 1 : d === 2 ? c - nx : c + nx;
      if (o >= 0 && o < nxy && colW[o] > 0) { s += colE[o]; w += colW[o]; }
    }
    return w > 0 ? s / w : 0;
  };
  const setFrozen = (a: number, on: boolean) => {
    const c = COL[a], p = PHI[a];
    if (on) {
      LOCK[a] = freezeLock(a);
      const e = LOCK[a] - mat.alpha * (mat.tsol - T[a]);
      EPS[a] = e; colW[c] += p; colE[c] += p * e; FROZ[a] = 1;
    } else {
      colW[c] -= p; colE[c] -= p * EPS[a]; EPS[a] = 0; FROZ[a] = 0;
    }
  };

  const layerTimes = new Map<number, number>();
  for (let i = 1; i < n; ++i) layerTimes.set(inp.layer[i], (layerTimes.get(inp.layer[i]) ?? 0) + time[i]);
  const lts = [...layerTimes.values()].filter((v) => v > 0).sort((p, q) => p - q);
  const ltMed = lts.length ? lts[lts.length >> 1] : ttot;
  const stepDt = Math.min(30, Math.max(1.5, Math.min(ttot / 120, ltMed)));
  const tAirLv = new Float32Array(nz);
  for (let k = 0; k < nz; ++k) tAirLv[k] = tAirAt((k + 0.5) * dz);
  let steps = 0;
  const latA = dx * dz, topA = dx * dx;
  const hBedC = 1 / (1 / 1500e-6 + (dz / 2) / kmm);

  let BAND = new Int32Array(0), bandList = new Int32Array(0), bandOld = new Float32Array(0), bandPos = new Int32Array(0);
  let lnA = new Int32Array(64), lnDg = new Float64Array(64), lnR = new Float64Array(64), lnUp = new Float64Array(64), lnDn = new Float64Array(64), lnC = new Float64Array(64), lnD = new Float64Array(64), lnG = new Float64Array(64), lnGT = new Float64Array(64);
  const CO = new Float64Array(6);
  const FANF = [0.6, 0.6, 0.6, 0.6, 0.3, 1];
  const FACE = [1.4 * vx, -1.4 * vx, 1.4 * vy, -1.4 * vy, 0.3, 0.6].map((f) => Math.max(0.3, f));
  const coef = (a: number, dtE: number, tOld: number, fanBase: number, depth: number, band: number) => {
    const zc = (KZ[a] + 0.5) * dz;
    const p = PHI[a];
    const C = rhoc * dx * dx * dz * Math.max(p, 0.05);
    const tAir = tAirLv[KZ[a]];
    const ix = KX[a], iy = KY[a];
    const ci = Math.min(ncx - 1, ((ix * dx) / cf) | 0) + Math.min(ncy - 1, ((iy * dx) / cf) | 0) * ncx;
    const jet = depth < 4 ? fanMap[ci] : 0;
    const hTop = H_FAN * (jet + 0.08 * fanBase);
    const hd0 = hDraft * SHADE[a];
    const tk = T[a] + 273, ak = tAir + 273;
    const hrad = 0.9 * 5.67e-8 * (tk * tk + ak * ak) * (tk + ak);
    let sg = 0, sgt = 0, ga = 0, gat = 0, gu = 0, gd = 0, gnt = 0;
    for (let d = 0; d < 6; ++d) {
      const b = NB[a * 6 + d];
      const vert = d >= 4;
      const area = vert ? topA : latA, dist = vert ? dz : dx;
      if (b >= 0 && PHI[b] >= PHI_MIN) {
        const q = PHI[b];
        const g = (((kmm * 2 * p * q) / (p + q)) * area) / dist;
        sg += g;
        gnt += g * T[b];
        if (band && vert && BAND[b] === band) { if (d === 4) gd = g; else gu = g; }
        else sgt += g * T[b];
        continue;
      }
      if (d === 4 && KZ[a] === 0) { const g = hBedC * topA * Math.max(p, 0.3); sg += g; sgt += g * bedT[COL[a]]; gnt += g * bedT[COL[a]]; continue; }
      const kk = KZ[a] + DZ[d], cc = (iy + DY[d]) * nx + ix + DX[d];
      const open = (ext[kk * nb8 + (cc >> 3)] >> (cc & 7)) & 1;
      if (d === 5 ? colH[COL[a]] > zc + 2 * dz && !open : !open) continue;
      const hfan = hTop * FANF[d] + AUXF[d] + hSl * SLF[d];
      const hd = d === 5 ? hDraft * TOPF[a] : hd0 * FACE[d];
      const hs = hBase + hrad + hfan + hd;
      const g = hs * 1e-6 * area;
      ga += g;
      gat += (g * ((hBase + hrad + hfan) * tAir + hd * env.draftTemp)) / hs;
    }
    CO[0] = C / dtE + sg + ga;
    CO[1] = (C / dtE) * tOld + sgt + gat;
    CO[2] = gu; CO[3] = gd;
    CO[4] = sg + ga; CO[5] = gnt + gat;
  };
  const creepTop = 1.2 / dz;
  const finish = (a: number, tNow: number, dtE: number) => {
    const g = CO[4];
    GI[a] = g; TI[a] = g > 0 ? CO[5] / g : T[a]; TR[a] = tNow;
    const p = PHI[a], tn = T[a];
    if (KZ[a] < creepTop && tn > mat.tsol) EPSZ[a] += dtE * invEta(tn, mat) * mat.rho * G * Math.max(0, colH[COL[a]] - (KZ[a] + 0.5) * dz) * 1e-3;
    if (p < PHI_MIN) return;
    if (FROZ[a]) {
      if (tn > mat.tsol + 3) setFrozen(a, false);
      else { const e = LOCK[a] - mat.alpha * (mat.tsol - tn); colE[COL[a]] += p * (e - EPS[a]); EPS[a] = e; }
    } else if (tn < mat.tsol) setFrozen(a, true);
  };

  const blurFan = (dt: number) => {
    for (let pass = 0; pass < 2; ++pass) {
      const src = pass === 0 ? fanDose : fanTmp, dst = pass === 0 ? fanTmp : fanMap;
      for (let j = 0; j < ncy; ++j) for (let i = 0; i < ncx; ++i) {
        let s = 0;
        for (let d = -6; d <= 6; ++d) {
          const ad = d < 0 ? -d : d, w = ad <= 3 ? 1 : (7 - ad) / 4;
          const ii = pass === 0 ? i + d : i, jj = pass === 0 ? j : j + d;
          if (ii < 0 || jj < 0 || ii >= ncx || jj >= ncy) continue;
          s += w * src[jj * ncx + ii];
        }
        dst[j * ncx + i] = pass === 0 ? s : Math.min(1, s / dt);
      }
    }
    fanDose.fill(0);
  };
  const NBC = new Int32Array(1);
  const bandLevel = (k: number, band: number, depth: number) => {
    let nb = NBC[0];
    for (let a = LHEAD[k]; a >= 0; a = LNEXT[a]) {
      BAND[a] = band; bandPos[a] = nb; bandList[nb] = a; bandOld[nb++] = T[a];
      if (draftOn && depth < 4 && (a + steps) % 4 === 0) SHADE[a] = shadeOf(a);
    }
    NBC[0] = nb;
  };
  const deepLevel = (k: number, dtE: number, fanBase: number, tNow: number, depth: number) => {
    for (let a = LHEAD[k]; a >= 0; a = LNEXT[a]) {
      coef(a, dtE, T[a], fanBase, depth, 0);
      T[a] = CO[1] / CO[0];
      finish(a, tNow, dtE);
    }
  };
  const solveColumn = (start: number, band: number, dt: number, fanBase: number, tNow: number) => {
    let m = 0;
    for (let a = start; a >= 0 && BAND[a] === band; a = NB[a * 6 + 5]) {
      if (m === lnA.length) {
        const g = (x: Float64Array) => { const y = new Float64Array(m * 2); y.set(x); return y; };
        const ga2 = new Int32Array(m * 2); ga2.set(lnA); lnA = ga2;
        lnDg = g(lnDg); lnR = g(lnR); lnUp = g(lnUp); lnDn = g(lnDn); lnC = g(lnC); lnD = g(lnD); lnG = g(lnG); lnGT = g(lnGT);
      }
      coef(a, dt, bandOld[bandPos[a]], fanBase, ST[0] - (KZ[a] + 0.5) * dz, band);
      lnA[m] = a; lnDg[m] = CO[0]; lnR[m] = CO[1]; lnUp[m] = CO[2]; lnDn[m] = CO[3]; lnG[m] = CO[4]; lnGT[m] = CO[5];
      m++;
    }
    for (let i = 0; i < m; ++i) {
      const sub = i > 0 ? -lnDn[i] : 0;
      const den = lnDg[i] - (i > 0 ? sub * lnC[i - 1] : 0);
      lnC[i] = -lnUp[i] / den;
      lnD[i] = (lnR[i] - (i > 0 ? sub * lnD[i - 1] : 0)) / den;
    }
    for (let i = m - 1; i >= 0; --i) T[lnA[i]] = lnD[i] - (i < m - 1 ? lnC[i] * T[lnA[i + 1]] : 0);
    for (let i = 0; i < m; ++i) { CO[4] = lnG[i]; CO[5] = lnGT[i]; finish(lnA[i], tNow, dt); }
  };
  const step = (tNow: number) => {
    const dt = stepDt;
    blurFan(dt);
    for (let k = 0; k < nz; ++k) if (levelDirty[k]) { floodLevel(k); levelDirty[k] = 0; }
    const fanBase = ST[1] / dt;
    hSl = sling ? 10 * Math.sqrt(ST[3] / dt / 1000) : 0;
    ST[3] = 0;
    ST[1] = 0;
    if (BAND.length < vcap) { BAND = new Int32Array(vcap); bandList = new Int32Array(vcap); bandOld = new Float32Array(vcap); bandPos = new Int32Array(vcap); }
    const band = steps + 1;
    NBC[0] = 0;
    let kBand = Math.max(0, Math.floor((ST[0] - 1.6) / dz)), inBand = 0;
    for (let k = Math.min(nz - 1, Math.floor(ST[0] / dz) + 2); k >= kBand; --k) {
      for (let a = LHEAD[k]; a >= 0; a = LNEXT[a]) inBand++;
      if (inBand > 12000 && ST[0] - (k + 0.5) * dz > 3 * dz) { kBand = k; break; }
    }
    for (let k = 0; k < nz; ++k) {
      if (LHEAD[k] < 0) continue;
      const depth = ST[0] - (k + 0.5) * dz;
      if (k >= kBand) { bandLevel(k, band, depth); continue; }
      const m = depth < 6 ? 8 : depth < 20 ? 32 : 128;
      if ((k + steps) % m !== 0) continue;
      deepLevel(k, dt * m, fanBase, tNow, depth);
    }
    const nb = NBC[0], rev = (steps & 1) !== 0;
    for (let j0 = 0; j0 < nb; ++j0) {
      const start = bandList[rev ? nb - 1 - j0 : j0];
      const dn = NB[start * 6 + 4];
      if (dn >= 0 && BAND[dn] === band) continue;
      solveColumn(start, band, dt, fanBase, tNow);
    }
    steps++;
    if (tNow >= nextCk && tNow < ttot) { ckNow = tNow; warpSolve(); nextCk += ckEvery; }
  };

  const ncol = nxy;
  const peeled = new Uint8Array(ncol);
  let wPlate = new Float64Array(0), plateMap = new Int32Array(0), plateCells = new Int32Array(0), plateContact = new Uint8Array(0);
  let warpOnsetZ = -1, holdRatio = 0;

  const colZn = new Float64Array(nxy), colEps0 = new Float64Array(nxy), colKap = new Float64Array(nxy), colHold = new Float64Array(nxy), colPull = new Float64Array(nxy);
  let ckNow = 0;
  const warpSolve = (final = false) => {
    const S0 = new Float64Array(ncol), S1 = new Float64Array(ncol), S2 = new Float64Array(ncol), M0 = new Float64Array(ncol), M1 = new Float64Array(ncol), W = new Float64Array(ncol);
    const contact = new Uint8Array(ncol);
    const dzm = dz * 1e-3;
    for (let a = 0; a < nv; ++a) {
      const p = PHI[a];
      if (p < PHI_MIN) continue;
      const c = COL[a];
      const E = mat.E * Math.min(1, p) * (FROZ[a] ? 1 : 1e-4);
      const z = (KZ[a] + 0.5) * dzm;
      const e = FROZ[a] ? EPS[a] : 0;
      S0[c] += E * dzm; S1[c] += E * z * dzm; S2[c] += E * (z * z * dzm + (dzm * dzm * dzm) / 12);
      M0[c] += E * e * dzm; M1[c] += E * e * z * dzm;
      W[c] += mat.rho * p * dzm * G;
      if (KZ[a] === 0) contact[c] = 1;
    }
    if (env.brim > 0) {
      const r = Math.ceil(env.brim / dx), base = contact.slice();
      for (let iy = 0; iy < ny; ++iy) for (let ix = 0; ix < nx; ++ix) {
        const c = iy * nx + ix;
        if (base[c] || S0[c] > 0) continue;
        let near = false;
        for (let dy = -r; dy <= r && !near; ++dy) for (let dxx = -r; dxx <= r; ++dxx) {
          const jx = ix + dxx, jy = iy + dy;
          if (jx < 0 || jy < 0 || jx >= nx || jy >= ny || dxx * dxx + dy * dy > r * r) continue;
          if (base[jy * nx + jx]) { near = true; break; }
        }
        if (!near) continue;
        const hb = hL * 1e-3, E = mat.E;
        S0[c] = E * hb; S1[c] = (E * hb * hb) / 2; S2[c] = (E * hb * hb * hb) / 3;
        contact[c] = 1;
      }
    }
    const map = new Int32Array(ncol).fill(-1);
    const cells: number[] = [];
    for (let c = 0; c < ncol; ++c) if (S0[c] > 0) { map[c] = cells.length; cells.push(c); }
    const m = cells.length;
    if (!m) return;
    const h = dx * 1e-3, nu = mat.nu, h2 = h * h;
    const D = new Float64Array(m), MT = new Float64Array(m), con = new Uint8Array(m), f = new Float64Array(m), diag = new Float64Array(m);
    const KB = new Float64Array(m), HOLD = new Float64Array(m);
    for (let j = 0; j < m; ++j) {
      const tb = bedT[cells[j]];
      KB[j] = ((mat.E * Math.min(1, Math.max(0.03, 1 / (1 + Math.exp((tb - mat.tsol + 12) / 4))))) / 4e-4) * h2;
      HOLD[j] = mat.hold * grip * Math.max(0.15, Math.exp(-(((tb - mat.bed) / 35) ** 2))) * Math.sqrt(dx);
    }
    let kb = 0;
    for (let j = 0; j < m; ++j) kb = Math.max(kb, KB[j]);
    for (let j = 0; j < m; ++j) {
      const c = cells[j];
      const zn = S1[c] / S0[c];
      D[j] = (S2[c] - S1[c] * zn) / (1 - nu * nu);
      MT[j] = (M1[c] - zn * M0[c]) / (1 - nu);
      con[j] = contact[c];
      f[j] = -W[c] * h2;
    }
    const L = new Int32Array(m).fill(-1), R = new Int32Array(m).fill(-1), U = new Int32Array(m).fill(-1), Dn = new Int32Array(m).fill(-1), RU = new Int32Array(m).fill(-1);
    for (let j = 0; j < m; ++j) {
      const c = cells[j], ix = c % nx;
      if (ix > 0) L[j] = map[c - 1];
      if (ix < nx - 1) R[j] = map[c + 1];
      if (c >= nx) Dn[j] = map[c - nx];
      if (c + nx < ncol) U[j] = map[c + nx];
      if (ix < nx - 1 && c + nx + 1 < ncol && R[j] >= 0 && U[j] >= 0) RU[j] = map[c + nx + 1];
    }
    for (let j = 0; j < m; ++j) {
      if (L[j] >= 0 && R[j] >= 0) {
        f[L[j]] -= MT[j]; f[j] += 2 * MT[j]; f[R[j]] -= MT[j];
        diag[L[j]] += D[j] / h2; diag[j] += (4 * D[j]) / h2; diag[R[j]] += D[j] / h2;
      }
      if (Dn[j] >= 0 && U[j] >= 0) {
        f[Dn[j]] -= MT[j]; f[j] += 2 * MT[j]; f[U[j]] -= MT[j];
        diag[Dn[j]] += D[j] / h2; diag[j] += (4 * D[j]) / h2; diag[U[j]] += D[j] / h2;
      }
      if (RU[j] >= 0) {
        const r = R[j], u = U[j], ru = RU[j];
        const Dq = (0.25 * (D[j] + D[r] + D[u] + D[ru]) * 2 * (1 - nu)) / h2;
        diag[j] += Dq; diag[r] += Dq; diag[u] += Dq; diag[ru] += Dq;
      }
    }
    let maxDiag = 0;
    for (let j = 0; j < m; ++j) maxDiag = Math.max(maxDiag, diag[j]);
    const reg = maxDiag * 1e-9 + kb * 1e-9;
    const spring = new Float64Array(m);
    const apply = (x: Float64Array, y: Float64Array) => {
      for (let j = 0; j < m; ++j) y[j] = (spring[j] + reg) * x[j];
      for (let j = 0; j < m; ++j) {
        const l = L[j], r = R[j], d = Dn[j], u = U[j];
        const hx = l >= 0 && r >= 0, hy = d >= 0 && u >= 0;
        const kxx = hx ? (x[l] - 2 * x[j] + x[r]) / h2 : 0, kyy = hy ? (x[d] - 2 * x[j] + x[u]) / h2 : 0;
        if (hx) { const mx = D[j] * (kxx + nu * kyy); y[l] += mx; y[j] -= 2 * mx; y[r] += mx; }
        if (hy) { const my = D[j] * (kyy + nu * kxx); y[d] += my; y[j] -= 2 * my; y[u] += my; }
        const ru = RU[j];
        if (ru >= 0) {
          const kxy = (x[ru] - x[r] - x[u] + x[j]) / h2;
          const mq = 0.25 * (D[j] + D[r] + D[u] + D[ru]) * 2 * (1 - nu) * kxy;
          y[j] += mq; y[ru] += mq; y[r] -= mq; y[u] -= mq;
        }
      }
    };
    const w = new Float64Array(m);
    if (plateMap.length === ncol) for (let j = 0; j < m; ++j) { const o = plateMap[cells[j]]; if (o >= 0 && o < wPlate.length) w[j] = wPlate[o]; }
    const rr = new Float64Array(m), zz = new Float64Array(m), pp = new Float64Array(m), Ap = new Float64Array(m);
    const solve = () => {
      apply(w, Ap);
      let fn = 0;
      for (let j = 0; j < m; ++j) { rr[j] = f[j] - Ap[j]; fn += f[j] * f[j]; }
      const tol = 1e-8 * fn;
      let rz = 0;
      for (let j = 0; j < m; ++j) { zz[j] = rr[j] / (diag[j] + spring[j] + reg); pp[j] = zz[j]; rz += rr[j] * zz[j]; }
      for (let it = 0, itMax = final ? 500 : 80; it < itMax; ++it) {
        apply(pp, Ap);
        let pAp = 0;
        for (let j = 0; j < m; ++j) pAp += pp[j] * Ap[j];
        if (!(pAp > 0)) break;
        const al = rz / pAp;
        let rn = 0;
        for (let j = 0; j < m; ++j) { w[j] += al * pp[j]; rr[j] -= al * Ap[j]; rn += rr[j] * rr[j]; }
        if (rn <= tol) break;
        let rz2 = 0;
        for (let j = 0; j < m; ++j) { zz[j] = rr[j] / (diag[j] + spring[j] + reg); rz2 += rr[j] * zz[j]; }
        const be = rz2 / rz;
        rz = rz2;
        for (let j = 0; j < m; ++j) pp[j] = zz[j] + be * pp[j];
      }
    };
    for (let j = 0; j < m; ++j) spring[j] = con[j] ? (peeled[cells[j]] ? 0 : KB[j]) : 0;
    let ratio = 0;
    for (let round = 0, rounds = final ? 4 : 2; round < rounds; ++round) {
      solve();
      let changed = false;
      ratio = 0;
      for (let j = 0; j < m; ++j) {
        if (!con[j]) continue;
        const c = cells[j];
        const pull = (KB[j] * w[j]) / h2;
        if (!peeled[c]) {
          ratio = Math.max(ratio, pull / HOLD[j]);
          if (pull > HOLD[j]) { peeled[c] = 1; changed = true; }
        }
        const want = peeled[c] ? (w[j] < 0 ? KB[j] : 0) : KB[j];
        if (want !== spring[j]) { spring[j] = want; changed = true; }
      }
      if (!changed) break;
    }
    holdRatio = Math.max(holdRatio, ratio);
    if (final) {
      for (let j = 0; j < m; ++j) {
        const c = cells[j];
        colZn[c] = S1[c] / S0[c];
        colEps0[c] = M0[c] / S0[c];
        const l = L[j], r = R[j], d = Dn[j], u = U[j];
        let kap = 0, nk = 0;
        if (l >= 0 && r >= 0) { kap += (w[l] - 2 * w[j] + w[r]) / h2; nk++; }
        if (d >= 0 && u >= 0) { kap += (w[d] - 2 * w[j] + w[u]) / h2; nk++; }
        colKap[c] = nk ? kap / nk : 0;
        colHold[c] = HOLD[j] / Math.sqrt(dx);
        colPull[c] = con[j] && !peeled[c] ? Math.max(0, (KB[j] * w[j]) / h2) / HOLD[j] : 0;
      }
    }
    if (warpOnsetZ < 0) for (let j = 0; j < m; ++j) if (peeled[cells[j]] && w[j] > 2e-5) { warpOnsetZ = ST[2]; break; }
    wPlate = w; plateMap = map; plateCells = Int32Array.from(cells); plateContact = con;
    {
      const cw = new Float32Array(ncol), cc = new Uint8Array(ncol);
      for (let j = 0; j < m; ++j) { cw[cells[j]] = Math.max(0, w[j] * 1000); cc[cells[j]] = con[j]; }
      ckList.push({ t: ckNow, w: cw, c: cc });
    }
  };

  const cellsEst = Math.max(1, Math.min(nxy, vmat / (Math.max(1, bz1) * 0.3) / (dx * dx)));
  const nCk = Math.max(3, Math.min(8, Math.floor(4000 / cellsEst)));
  const ckEvery = ttot / nCk;
  let nextCk = ckEvery;
  const ckList: { t: number; w: Float32Array; c: Uint8Array }[] = [];

  const NB8 = [-1, 1, -fx, fx, -fx - 1, -fx + 1, fx - 1, fx + 1];
  let lsCap = 0, lsDg = new Float64Array(0), lsRhs = lsDg, lsNb = new Int32Array(0), lsKn = lsDg, lsW = lsDg, lsR = lsDg, lsZ = lsDg, lsP = lsDg, lsAp = lsDg;
  let bfsCap = 0, bfsD = new Int16Array(0), bfsQ = new Int32Array(0), collisions = 0, collideZ = -1;
  const collideLayers = new Set<number>();
  const levColl = new Uint8Array(nz);
  const layerSolve = (layerId: number) => {
    const m = nCells;
    if (!m) return;
    for (let j = 0; j < m; ++j) local[cCell[j]] = j;
    const dfm = df * 1e-3;
    const A = dfm * dfm;
    if (lsCap < m) {
      lsCap = Math.max(m, lsCap * 2);
      lsDg = new Float64Array(lsCap); lsRhs = new Float64Array(lsCap); lsNb = new Int32Array(lsCap * 8); lsKn = new Float64Array(lsCap * 8);
      lsW = new Float64Array(lsCap); lsR = new Float64Array(lsCap); lsZ = new Float64Array(lsCap); lsP = new Float64Array(lsCap); lsAp = new Float64Array(lsCap);
    }
    const dg = lsDg, rhs = lsRhs, nb = lsNb, kn = lsKn;
    nb.fill(-1, 0, m * 8);
    for (let j = 0; j < m; ++j) {
      const c = cCell[j], cnt = cCnt[j];
      const J = cJ[j] / cnt, hm = (cH[j] / cnt) * 1e-3;
      const ks = (cPhi[j] * A) / (J * hm) + 1e-9;
      dg[j] = ks;
      rhs[j] = mat.rho * G * hm * A + ks * Math.max(0, (cNs[j] > 0 ? cWb[j] / cNs[j] : 0) - 0.5 * hm);
      for (let d = 0; d < 8; ++d) {
        const o = c + NB8[d];
        if (o < 0 || o >= stamp.length || stamp[o] !== layerId) continue;
        const l = local[o];
        if (l < 0) continue;
        const kk = (hm / (1.5 * (J + cJ[l] / cCnt[l]))) * (d < 4 ? 1 : 0.5);
        nb[j * 8 + d] = l; kn[j * 8 + d] = kk; dg[j] += kk;
      }
    }
    const w = lsW, r = lsR, z = lsZ, p = lsP, Ap = lsAp;
    for (let j = 0; j < m; ++j) w[j] = rhs[j] / dg[j];
    const mul = (x: Float64Array, y: Float64Array) => {
      for (let j = 0; j < m; ++j) {
        let s = dg[j] * x[j];
        for (let d = 0; d < 8; ++d) { const l = nb[j * 8 + d]; if (l >= 0) s -= kn[j * 8 + d] * x[l]; }
        y[j] = s;
      }
    };
    mul(w, Ap);
    let rz = 0, bn = 0;
    for (let j = 0; j < m; ++j) { r[j] = rhs[j] - Ap[j]; z[j] = r[j] / dg[j]; p[j] = z[j]; rz += r[j] * z[j]; bn += (rhs[j] * rhs[j]) / (dg[j] * dg[j]); }
    for (let it = 0; it < 120 && rz > 1e-9 * bn; ++it) {
      mul(p, Ap);
      let pAp = 0;
      for (let j = 0; j < m; ++j) pAp += p[j] * Ap[j];
      if (!(pAp > 0)) break;
      const al = rz / pAp;
      let rz2 = 0;
      for (let j = 0; j < m; ++j) { w[j] += al * p[j]; r[j] -= al * Ap[j]; z[j] = r[j] / dg[j]; rz2 += r[j] * z[j]; }
      const be = rz2 / rz;
      rz = rz2;
      for (let j = 0; j < m; ++j) p[j] = z[j] + be * p[j];
    }
    if (bfsCap < m) { bfsCap = Math.max(m, bfsCap * 2); bfsD = new Int16Array(bfsCap); bfsQ = new Int32Array(bfsCap); }
    let qh = 0, qt = 0;
    for (let j = 0; j < m; ++j) { if (cPhi[j] >= 0.75) { bfsD[j] = 0; bfsQ[qt++] = j; } else bfsD[j] = 10; }
    while (qh < qt) {
      const j = bfsQ[qh++], dj = bfsD[j] + 1;
      if (dj >= 10) continue;
      for (let d = 0; d < 8; ++d) { const l = nb[j * 8 + d]; if (l >= 0 && bfsD[l] > dj) { bfsD[l] = dj; bfsQ[qt++] = l; } }
    }
    let hits = 0;
    for (let j = 0; j < m; ++j) {
      const c = cCell[j], cnt = cCnt[j];
      wTop[c] = w[j] > 0 ? Math.min(w[j], 0.004, Math.max(0, cGap[j]) * 1e-3) : 0;
      const hl = cH[j] / cnt, inherit = cNs[j] > 0 ? cUb[j] / cNs[j] : 0;
      if (inherit > 0.5 * hl) hits++;
      let up = inherit * 0.5;
      if (cPhi[j] < 0.75) {
        const eps = mat.alpha * Math.max(0, mat.tsol - cT[j] / cnt);
        const d = bfsD[j] * df;
        up += ((0.67 * eps) / hl) * d * d * 0.5 * (1 - cPhi[j]);
      }
      upTop[c] = Math.min(3, up);
      local[c] = -1;
    }
    if (hits >= 3) { collisions++; if (collideZ < 0) collideZ = ST[2]; collideLayers.add(layerId); levColl[Math.min(nz - 1, Math.floor(ST[2] / dz))] = 1; }
    for (let s = 0; s < nSamp; ++s) { sag[sMove[s]] += wTop[sCell[s]] * 1000; curl[sMove[s]] += upTop[sCell[s]]; }
    nCells = 0;
  };

  let curLayer = -1;
  const PB = new Float64Array(7);
  const probe = (ox: number, oy: number, weight: number) => {
    const pZb = PB[5], pH = PB[6];
    if (pZb < 0.6 * pH + 0.1) { PB[0] += weight; return; }
    const ci = Math.floor((PB[3] + ox - fx0) / df), cj = Math.floor((PB[4] + oy - fy0) / df);
    if (ci < 0 || cj < 0 || ci >= fx || cj >= fy) return;
    const c = cj * fx + ci;
    const own = stamp[c] === curLayer;
    const top = own ? zPrev[c] : zTop[c];
    if (top >= pZb - 0.6 * pH) { PB[0] += weight; PB[1] += weight * (own ? wPrev[c] : wTop[c]); PB[2] += weight * (own ? upPrev[c] : upTop[c]); }
  };
  const side = (qx: number, qy: number, z: number, hgt: number) => {
    const ci = Math.floor((qx - fx0) / df), cj = Math.floor((qy - fy0) / df);
    if (ci < 0 || cj < 0 || ci >= fx || cj >= fy) return 0;
    const c = cj * fx + ci;
    return stamp[c] === curLayer || zTop[c] >= z - 0.5 * hgt ? 1 : 0;
  };

  const samplesPerMove = new Uint16Array(n);
  const voxM = new Int32Array(n).fill(-1), tEqM = new Float32Array(n), tauM = new Float32Array(n), tExitM = new Float32Array(n);
  const frameEvery = Math.max(1, Math.ceil(layerTimes.size / 240));
  let layerSeen = 0, frameBuf = new Uint8Array(1 << 20), frameLen = 0;
  const frameTs: number[] = [], frameOffs: number[] = [0];
  const captureFrame = (tc: number) => {
    if (frameLen + nv > frameBuf.length) { const b = new Uint8Array(Math.max(frameBuf.length * 2, frameLen + nv)); b.set(frameBuf.subarray(0, frameLen)); frameBuf = b; }
    for (let a = 0; a < nv; ++a) { const v = T[a]; frameBuf[frameLen + a] = v <= 0 ? 0 : v >= 255 ? 255 : v; }
    frameLen += nv;
    frameTs.push(tc); frameOffs.push(frameLen);
  };
  const levS = new Float64Array(nz), levL = new Float64Array(nz);
  const colLast = new Int32Array(nxy).fill(-1), colPrev = new Int32Array(nxy).fill(-1);
  let nextStep = stepDt, samples = 0;
  const MS = new Float64Array(9);
  let retracted = false, lastExtrude = -1;
  const etaRefInv = invEta(mat.tRef, mat), healK = 1 / (etaRefInv * mat.tau0);
  let hotCount = 0, extrCount = 0;
  const hotByLayer = new Map<number, [number, number]>();
  let lastKey = -1, lastA = -1;

  const moveStep = (i: number) => {
    const ty = type[i] & 0x7f;
    if (sling) ST[3] += Math.abs(pos[i * 3 + 1] - pos[i * 3 - 2]);
    const dtm = time[i];
    const pa = inp.pa[inp.state[i]];
    if (ty === 1) { const r = Math.max(0, -inp.de[i]) * FIL_AREA; MS[2] -= r; MS[3] += r; retracted = true; MS[0] += dtm; return; }
    if (ty === 2) { const r = Math.max(0, inp.de[i]) * FIL_AREA; MS[2] += r; MS[3] = Math.max(0, MS[3] - r); MS[0] += dtm; return; }
    if (ty === 9) { if (inp.de[i] < 0) { MS[2] += inp.de[i] * FIL_AREA; MS[3] -= inp.de[i] * FIL_AREA; retracted = true; } MS[0] += dtm; return; }
    if (ty === 8) {
      if (lastExtrude >= 0 && !retracted && dtm > 0) { const r = (env.retract + (mods.retractAdd ?? 0)) * FIL_AREA; MS[2] -= r; MS[3] += r; retracted = true; }
      else if (mods.retractAdd && retracted && (type[i - 1] & 0x7f) !== 8) { MS[2] -= mods.retractAdd * FIL_AREA; MS[3] += mods.retractAdd * FIL_AREA; }
      const Tn = temp[i];
      const tau = 0.035 * Math.sqrt(viscosity(Tn, mat) / viscosity(mat.tRef, mat));
      const push = Math.max(0, MS[2]) * (1 - Math.exp(-dtm / tau));
      MS[2] -= push;
      const ooze = push + mat.drip * dtm * Math.exp(0.05 * (Tn - mat.tRef)) * Math.exp(-MS[3] / 1.2);
      const px = pos[i * 3 - 3], py = pos[i * 3 - 2], pz = pos[i * 3 - 1];
      const qx = pos[i * 3], qy = pos[i * 3 + 1];
      const len = Math.hypot(qx - px, qy - py);
      let gap = 0;
      for (let s = 1; s <= 4; ++s) {
        const ci = Math.floor((px + ((qx - px) * s) / 5 - fx0) / df), cj = Math.floor((py + ((qy - py) * s) / 5 - fy0) / df);
        if (ci >= 0 && cj >= 0 && ci < fx && cj < fy && zTop[cj * fx + ci] < pz - 1) gap++;
      }
      string[i] = 1 - Math.exp((-ooze * mat.string * Math.min(len, 30) * (0.3 + 0.7 * (gap / 4))) / 0.6);
      MS[0] += dtm;
      return;
    }
    if (ty !== 10) { MS[0] += dtm; return; }
    const x1 = pos[i * 3], y1 = pos[i * 3 + 1], z1 = pos[i * 3 + 2];
    const x0p = pos[i * 3 - 3], y0p = pos[i * 3 - 2], z0p = pos[i * 3 - 1];
    if (!(z1 > 0)) { MS[0] += dtm; return; }
    const ly = inp.layer[i];
    if (ly !== curLayer) {
      if (curLayer >= 0) { layerSolve(curLayer); if (++layerSeen % frameEvery === 0) captureFrame(MS[0]); }
      nSamp = 0;
      curLayer = ly;
    }
    lastExtrude = i;
    retracted = false;
    MS[3] = 0;
    const v = inp.actual && inp.actual[i] > 0 ? inp.actual[i] : vpk[i];
    const Q = inp.mm3[i] * v;
    const Tset = temp[i];
    MS[1] += (inp.mm3[i] * feed[i] - MS[1]) * (1 - Math.exp(-dtm / 1.5));
    const qc = env.maxFlow * Math.log(Math.max(1.5, (Tset - 25) / 25));
    const tExit = Tset - (Tset - 25) * Math.exp(-qc / Math.max(MS[1], 0.05));
    const tauP = 0.035 * Math.sqrt(viscosity(tExit, mat) / viscosity(mat.tRef, mat));
    const kpa = pa > 0 ? pa : 0.035;
    MS[2] += (Q * Math.min(tauP, kpa + 0.02) - MS[2]) * (1 - Math.exp(-dtm / Math.max(tauP, 1e-3)));
    const press = (Q / Math.max(1, env.maxFlow)) * Math.min(50, invEta(Tset - 25, mat) / Math.max(1e-12, invEta(tExit, mat)));
    const under = Math.min(0.9, Math.max(0, 1 - 2.6 / Math.max(1e-6, press), 1 - (1.35 * env.maxFlow) / Math.max(1e-6, Q), (mat.tsol + 70 - tExit) / 60));
    flow[i] = under;
    {
      const ll = Math.hypot(x1 - x0p, y1 - y0p);
      const blob = Math.min(0.15, Math.max(0, tauP - kpa)) * inp.mm3[i] * Math.max(0, vpk[i] - vend[i]);
      if (blob > MS[8]) MS[8] = blob;
      MS[7] += ll;
      if (under > 0.05) MS[6] += ll;
      if (under > MS[5]) MS[5] = under;
    }
    sheen[i] = Math.min(1, Math.max(0, 0.55 + (tExit - mat.tRef) / 20 - 0.12 * (fan[i] / 100)));

    const hgt = inp.height[i] >= 0.6 * hL ? inp.height[i] : hL;
    const w = inp.height[i] >= 0.6 * hL && inp.width[i] > 0 ? inp.width[i] : Math.min(2, inp.mm3[i] / hgt) || 0.45;
    const len = Math.hypot(x1 - x0p, y1 - y0p, z1 - z0p);
    const ns = Math.max(1, Math.min(4000, Math.ceil(len / (df * 2))));
    const ds = len / ns, dts = dtm / ns;
    const dV = inp.mm3[i] * ds;
    const nxv = len > 0 ? -(y1 - y0p) / len : 0, nyv = len > 0 ? (x1 - x0p) / len : 0;
    const wm = w * 1e-3, hm = hgt * 1e-3;
    const hAirFan = hBase + H_RAD + H_FAN * ((fan[i] / 100) * partFan + 0.1) + hAux * 0.6 + hSl * 0.5;
    const cellV = dx * dx * dz;
    let tSum = 0, hotHere = 0, wSum = 0, lastHeal = 1;
    for (let s = 0; s < ns; ++s) {
      const u = (s + 0.5) / ns;
      const x = x0p + (x1 - x0p) * u, y = y0p + (y1 - y0p) * u, z = z0p + (z1 - z0p) * u;
      const ts = MS[0] + (s + 0.5) * dts;
      const ix = Math.min(nx - 2, Math.max(1, Math.floor((x - x0) / dx)));
      const iy = Math.min(ny - 2, Math.max(1, Math.floor((y - y0) / dx)));
      const iz = Math.min(nz - 2, Math.max(0, Math.floor(Math.max(0, z - hL / 2) / dz)));
      const key = iz * nxy + iy * nx + ix;
      const colI = iy * nx + ix;
      const cl = colLast[colI];
      let a = key === lastKey ? lastA : cl >= 0 && KZ[cl] === iz ? cl : find(ix, iy, iz);
      let below = a >= 0 && LAY[a] !== ly && PHI[a] > 0.05 ? a : -1;
      if (below < 0) {
        const cb = colLast[colI];
        if (cb >= 0 && LAY[cb] !== ly && PHI[cb] > 0.05 && KZ[cb] < iz && KZ[cb] >= iz - 3) below = cb;
        else if (cb >= 0 && LAY[cb] === ly && colPrev[colI] >= 0 && KZ[colPrev[colI]] < iz && KZ[colPrev[colI]] >= iz - 3 && PHI[colPrev[colI]] > 0.05) below = colPrev[colI];
        else for (let k = 1; below < 0 && k <= 3 && iz - k >= 0; ++k) { const b = find(ix, iy, iz - k); if (b >= 0 && PHI[b] > 0.05 && LAY[b] !== ly) { below = b; break; } }
      }
      const zb = z - hgt;
      let tSub: number;
      if (below >= 0) { const g = GI[below]; tSub = g > 0 ? TI[below] + (T[below] - TI[below]) * Math.exp((-(ts - TR[below]) * g) / (rhoc * cellV * (PHI[below] > 0.05 ? PHI[below] : 0.05))) : T[below]; }
      else if (zb < 0.6 * hgt + 0.1) tSub = bedT[iy * nx + ix];
      else tSub = tAirLv[iz];
      PB[0] = 0; PB[1] = 0; PB[2] = 0; PB[3] = x; PB[4] = y; PB[5] = zb; PB[6] = hgt;
      const fc = Math.floor((y - fy0) / df) * fx + Math.floor((x - fx0) / df);
      probe(0, 0, 0.5);
      probe(nxv * w * 0.35, nyv * w * 0.35, 0.25);
      probe(-nxv * w * 0.35, -nyv * w * 0.35, 0.25);
      const sup = PB[0], wb = PB[1], pUb = PB[2];
      const lat = side(x + nxv * w, y + nyv * w, z, hgt) + side(x - nxv * w, y - nyv * w, z, hgt);
      const tAir = tAirLv[iz];
      const hd = hDraft * (a >= 0 ? TOPF[a] : 1);
      const hAir = hAirFan + hd;
      const tAirEff = (hAirFan * tAir + hd * env.draftTemp) / hAir;
      const gSub = (sup * mat.k * wm) / (hm / 2);
      const gLat = (lat * mat.k * hm) / wm;
      const gAir = hAir * (wm + (2 - lat) * hm);
      const gs = gSub + gLat + gAir;
      const tLat = a >= 0 && PHI[a] > 0.05 && LAY[a] === ly && GI[a] > 0 ? TI[a] + (T[a] - TI[a]) * Math.exp((-(ts - TR[a]) * GI[a]) / (rhoc * cellV * PHI[a])) : tSub;
      const tEq = (gSub * tSub + gLat * tLat + gAir * tAirEff) / gs;
      const tau = (mat.rho * mat.cp * wm * hm) / gs;
      let soak = 0;
      if (tEq + 0.5 > mat.tsol) {
        const vt = below;
        if (vt >= 0 && TI[vt] < mat.tsol && GI[vt] > 0) soak = Math.min(120, (cellC(vt) / GI[vt]) * Math.max(0, Math.log(Math.max(1, tEq - TI[vt]) / Math.max(0.5, mat.tsol - TI[vt]))));
        else soak = vt >= 0 ? 120 : 30;
      }
      const J = sup > 0.99 && soak === 0 ? 1 / mat.E + tau * 0.15 * invEta(tExit, mat) : compliance(tExit, tEq, tau, soak, mat);
      const tIf = 0.5 * (tExit + tSub);
      if ((s & 3) === 0 || s === ns - 1) lastHeal = sup > 0.2 ? Math.min(1, Math.sqrt(Math.sqrt(fluidInt(tIf, tEq, tau, soak, mat, 4) * healK))) : 1;
      const heal = lastHeal;
      wSum += heal;
      if (below >= 0) {
        WS[below] += heal; WN[below] += 1;
        if (KZ[below] < creepTop && tSub > mat.tsol && LAY[below] < ly - 1) EPSZ[below] += 2e5 * (w / Math.max(1, feed[i])) * invEta(tSub, mat);
      }
      tSum += tSub;
      if (tSub > MS[4]) MS[4] = tSub;
      extrCount++;
      if (tSub > mat.tsol + 35) { hotCount++; hotHere++; }

      let fresh = false;
      if (a < 0) { a = add(ix, iy, iz, tSub); fresh = true; }
      lastKey = key; lastA = a;
      voxM[i] = a; tEqM[i] = tEq; tauM[i] = tau;
      if (colLast[colI] !== a) { colPrev[colI] = colLast[colI]; colLast[colI] = a; }
      const Cv = rhoc * cellV * PHI[a];
      const tNow = PHI[a] > 0 && GI[a] > 0 ? TI[a] + (T[a] - TI[a]) * Math.exp((-(ts - TR[a]) * GI[a]) / (rhoc * cellV * (PHI[a] > 0.05 ? PHI[a] : 0.05))) : PHI[a] > 0 ? T[a] : tSub;
      const Ca = rhoc * dV;
      T[a] = (Cv * tNow + Ca * (tExit - ((tExit - tAirEff) * gAir) / gs)) / (Cv + Ca);
      const pOld = PHI[a];
      PHI[a] = Math.min(1, pOld + dV / cellV);
      if (pOld < PHI_MIN && PHI[a] >= PHI_MIN) { occ[iz * nb8 + (COL[a] >> 3)] |= 1 << (COL[a] & 7); levelDirty[iz] = 1; }
      TR[a] = ts;
      LAY[a] = ly;
      if (fresh || GI[a] <= 0) { coef(a, stepDt, T[a], fan[i] / 100, 0, 0); GI[a] = CO[4]; TI[a] = CO[4] > 0 ? CO[5] / CO[4] : T[a]; }
      if (FROZ[a]) {
        if (T[a] > mat.tsol + 3) { PHI[a] = pOld; setFrozen(a, false); PHI[a] = Math.min(1, pOld + dV / cellV); }
      }
      const col = iy * nx + ix;
      if (z > colH[col]) colH[col] = z;
      const cfi = Math.min(ncx - 1, Math.max(0, Math.floor((x - x0) / cf))) + Math.min(ncy - 1, Math.max(0, Math.floor((y - y0) / cf))) * ncx;
      fanDose[cfi] += ((fan[i] / 100) * partFan + 0.1) * dts;
      ST[1] += ((fan[i] / 100) * partFan + 0.1) * dts;
      ST[0] = z;
      if (z > ST[2]) ST[2] = z;

      const rad = Math.max(w / 2, ds / 2) + df * 0.3;
      const cxc = Math.floor((x - fx0) / df), cyc = Math.floor((y - fy0) / df);
      const ci0 = Math.floor((x - rad - fx0) / df), ci1 = Math.floor((x + rad - fx0) / df);
      const cj0 = Math.floor((y - rad - fy0) / df), cj1 = Math.floor((y + rad - fy0) / df);
      for (let cj = cj0; cj <= cj1; ++cj) for (let ci = ci0; ci <= ci1; ++ci) {
        if (ci < 0 || cj < 0 || ci >= fx || cj >= fy) continue;
        const cx = fx0 + (ci + 0.5) * df, cy = fy0 + (cj + 0.5) * df;
        const ex = cx - x, ey = cy - y;
        if (ex * ex + ey * ey > rad * rad && !(ci === cxc && cj === cyc)) continue;
        const c = cj * fx + ci;
        if (stamp[c] !== curLayer) {
          zPrev[c] = zTop[c]; wPrev[c] = wTop[c]; upPrev[c] = upTop[c]; stamp[c] = curLayer;
          if (nCells === cap) growCells();
          local[c] = nCells;
          cCell[nCells] = c; cJ[nCells] = 0; cPhi[nCells] = 0; cWb[nCells] = 0; cH[nCells] = 0; cCnt[nCells] = 0; cNs[nCells] = 0; cT[nCells] = 0; cUb[nCells] = 0; cGap[nCells] = 1e9;
          nCells++;
        }
        const l = local[c];
        cJ[l] += J; cH[l] += hgt; cCnt[l] += 1; cT[l] += tSub;
        const gp = zb - zPrev[c];
        if (gp < cGap[l]) cGap[l] = gp;
        if (sup > cPhi[l]) cPhi[l] = sup;
        if (sup > 0) { cWb[l] += wb / sup; cUb[l] += pUb / sup; cNs[l] += 1; }
        if (z > zTop[c]) zTop[c] = z;
      }
      if (fc >= 0 && fc < zTop.length) {
        if (nSamp === sMove.length) {
          const a2 = new Int32Array(sMove.length * 2); a2.set(sMove); sMove = a2;
          const b2 = new Int32Array(sCell.length * 2); b2.set(sCell); sCell = b2;
        }
        sMove[nSamp] = i; sCell[nSamp] = fc; nSamp++;
        if (samplesPerMove[i] < 65535) samplesPerMove[i]++;
      }
      levS[iz] += feed[i] * ds; levL[iz] += ds;
      samples++;
    }
    thermal[i] = tSum / ns;
    tExitM[i] = tExit;
    weld[i] = wSum / ns;
    const hb = hotByLayer.get(ly);
    if (hb) { hb[0] += ns; hb[1] += hotHere; } else hotByLayer.set(ly, [ns, hotHere]);
    MS[0] += dtm;
  };
  for (let i = 1; i < n; ++i) {
    while (MS[0] >= nextStep) { step(nextStep); nextStep += stepDt; }
    moveStep(i);
  }
  if (curLayer >= 0) layerSolve(curLayer);
  for (let k = 0; k < 3; ++k) { step(nextStep); nextStep += stepDt; }
  ckNow = Math.max(MS[0], ckList.length ? ckList[ckList.length - 1].t : 0);
  warpSolve(true);
  captureFrame(MS[0]);

  let maxSag = 0, sagX = 0, sagY = 0, sagZ = 0;
  for (let i = 1; i < n; ++i) {
    if ((type[i] & 0x7f) !== 10) continue;
    if (samplesPerMove[i]) { sag[i] /= samplesPerMove[i]; curl[i] /= samplesPerMove[i]; }
    if (sag[i] > maxSag) { maxSag = sag[i]; sagX = pos[i * 3]; sagY = pos[i * 3 + 1]; sagZ = pos[i * 3 + 2]; }
  }

  let maxWarp = 0, warpX = 0, warpY = 0, collMoves = 0;
  const liftMean = new Float32Array(n), curlMean = new Float32Array(n);
  const colM = new Int32Array(n).fill(-1);
  for (let j = 0; j < plateCells.length; ++j) {
    const c = plateCells[j], wv = wPlate[j] * 1000;
    if (plateContact[j] && wv > maxWarp) { maxWarp = wv; warpX = x0 + ((c % nx) + 0.5) * dx; warpY = y0 + (Math.floor(c / nx) + 0.5) * dx; }
  }
  for (let i = 1; i < n; ++i) {
    if ((type[i] & 0x7f) !== 10) continue;
    const ax = pos[i * 3 - 3], ay = pos[i * 3 - 2], bx = pos[i * 3], by = pos[i * 3 + 1];
    const segs = Math.max(1, Math.min(12, Math.ceil(Math.hypot(bx - ax, by - ay) / (3 * dx))));
    let wMax = 0, wSum = 0, cMax = 0, cSum = 0, hit = 0, bW = -1, bC = -1;
    for (let q = 0; q < segs; ++q) {
      const u = (q + 0.5) / segs;
      const ix = Math.floor((ax + (bx - ax) * u - x0) / dx), iy = Math.floor((ay + (by - ay) * u - y0) / dx);
      if (ix < 0 || iy < 0 || ix >= nx || iy >= ny) continue;
      let o = plateMap[iy * nx + ix];
      for (let r = 1; o < 0 && r <= 2; ++r) for (let dy = -r; dy <= r && o < 0; ++dy) for (let dxx = -r; dxx <= r && o < 0; ++dxx) {
        const jx = ix + dxx, jy = iy + dy;
        if (jx >= 0 && jy >= 0 && jx < nx && jy < ny) o = plateMap[jy * nx + jx];
      }
      if (o < 0) continue;
      const wv = Math.max(0, wPlate[o] * 1000);
      hit++;
      if (wv > bW) { bW = wv; bC = plateCells[o]; }
      if (plateContact[o]) { wSum += wv; if (wv > wMax) wMax = wv; } else { cSum += wv; if (wv > cMax) cMax = wv; }
    }
    if (!hit) continue;
    colM[i] = bC;
    warp[i] = wMax; liftMean[i] = wSum / hit;
    curl[i] += cMax; curlMean[i] = curl[i] - cMax + cSum / hit;
    const hz = inp.height[i] > 0 ? inp.height[i] : hL;
    if (curl[i] > 0.5 * hz) {
      collMoves++;
      const z = pos[i * 3 + 2];
      if (collideZ < 0 || z < collideZ) collideZ = z;
      levColl[Math.min(nz - 1, Math.floor(z / dz))] = 1;
    }
  }


  const ZR = new Float32Array(nv);
  let crackRisk = 0, crackZ = 0, minWeld = 1, maxFoot = 0;
  const nuF = 1 / (1 - mat.nu);
  for (let a = 0; a < nv; ++a) {
    const p = PHI[a];
    if (p < PHI_MIN || !FROZ[a] || KZ[a] < 2) continue;
    const c = COL[a];
    let open = 0;
    for (let d = 0; d < 4; ++d) { const b = NB[a * 6 + d]; if (b < 0 || PHI[b] < PHI_MIN) open++; }
    const heal = WN[a] > 0 ? WS[a] / WN[a] : 1;
    if (open > 0 && WN[a] >= 2 && heal < minWeld) minWeld = heal;
    const zm = (KZ[a] + 0.5) * dz * 1e-3;
    const sx = mat.E * Math.min(1, p) * nuF * (colEps0[c] + colKap[c] * (zm - colZn[c]) - EPS[a]);
    const sz = 0.3 * Math.abs(sx) * (0.25 + 0.375 * Math.min(2, open));
    const risk = sz / (mat.sigZ * Math.max(0.05, heal));
    ZR[a] = risk;
    if (open > 0 && risk > crackRisk) { crackRisk = risk; crackZ = (KZ[a] + 0.5) * dz; }
  }
  const compOf = new Int32Array(nxy).fill(-1);
  const comps: { cells: number[]; area: number }[] = [];
  for (let j = 0; j < plateCells.length; ++j) {
    const c0 = plateCells[j];
    if (compOf[c0] >= 0) continue;
    const id = comps.length, cells: number[] = [c0];
    compOf[c0] = id;
    for (let q = 0; q < cells.length; ++q) {
      const c = cells[q], ix = c % nx;
      for (let d = 0; d < 4; ++d) {
        const o = d === 0 ? (ix > 0 ? c - 1 : -1) : d === 1 ? (ix < nx - 1 ? c + 1 : -1) : d === 2 ? c - nx : c + nx;
        if (o >= 0 && o < nxy && compOf[o] < 0 && plateMap[o] >= 0) { compOf[o] = id; cells.push(o); }
      }
    }
    comps.push({ cells, area: cells.length });
  }
  const nc = Math.min(comps.length, 32);
  const order = comps.map((cp, i) => [cp.area, i]).sort((p, q) => q[0] - p[0]).slice(0, nc).map((v) => v[1]);
  const slot = new Int32Array(comps.length).fill(-1);
  order.forEach((ci, k) => { slot[ci] = k; });
  const SA = new Float64Array(nc * nz), SXm = new Float64Array(nc * nz), SYm = new Float64Array(nc * nz), SXX = new Float64Array(nc * nz), SYY = new Float64Array(nc * nz), SXY = new Float64Array(nc * nz);
  for (let a = 0; a < nv; ++a) {
    if (PHI[a] < PHI_MIN) continue;
    const ci = compOf[COL[a]];
    if (ci < 0 || slot[ci] < 0) continue;
    const o = slot[ci] * nz + KZ[a], A = Math.min(1, PHI[a]) * dx * dx, x = (KX[a] + 0.5) * dx, y = (KY[a] + 0.5) * dx;
    SA[o] += A; SXm[o] += A * x; SYm[o] += A * y; SXX[o] += A * x * x; SYY[o] += A * y * y; SXY[o] += A * x * y;
  }
  const leanLev = new Float32Array(nc * nz), dirX = new Float32Array(nc * nz), dirY = new Float32Array(nc * nz);
  let maxLean = 0, leanZ = 0, tipZ = -1, tipMargin = Infinity;
  const Iz = new Float64Array(nz), P0 = new Float64Array(nz);
  for (let k0 = 0; k0 < nc; ++k0) {
    const cp = comps[order[k0]];
    let bA = 0, bx = 0, by = 0, bxx = 0, byy = 0, bxy = 0, hs2 = 0, pr = 0;
    for (const c of cp.cells) {
      const j = plateMap[c];
      if (j < 0 || !plateContact[j] || peeled[c]) continue;
      const x = ((c % nx) + 0.5) * dx, y = (Math.floor(c / nx) + 0.5) * dx, A = dx * dx;
      bA += A; bx += A * x; by += A * y; bxx += A * x * x; byy += A * y * y; bxy += A * x * y; hs2 += colHold[c] * A; pr += colPull[c] * A;
    }
    let bIx = 0, bIy = 0, bIxy = 0, bcx = 0, bcy = 0;
    if (bA > 0) { bcx = bx / bA; bcy = by / bA; bIx = byy - bA * bcy * bcy; bIy = bxx - bA * bcx * bcx; bIxy = bxy - bA * bcx * bcy; }
    let Sb = 0, reach = 0;
    if (bA > 0) {
      Sb = Infinity;
      for (let q = 0; q < 8; ++q) {
        const ang = (q * Math.PI) / 8, ux = Math.cos(ang), uy = Math.sin(ang);
        const In = ux * ux * bIy + 2 * ux * uy * bIxy + uy * uy * bIx;
        let cmax = 0;
        for (const c of cp.cells) {
          const j = plateMap[c];
          if (j < 0 || !plateContact[j] || peeled[c]) continue;
          cmax = Math.max(cmax, Math.abs((((c % nx) + 0.5) * dx - bcx) * ux + ((Math.floor(c / nx) + 0.5) * dx - bcy) * uy) + dx / 2);
        }
        const S = (Math.max(In, (bA * dx * dx) / 12) * 1e-12) / (cmax * 1e-3);
        if (S < Sb) { Sb = S; reach = cmax; }
      }
      pr /= bA;
    }
    const holdMean = bA > 0 ? hs2 / bA : 0;
    if (bA <= 0) continue;
    let tA = 0, tX = 0, tY = 0, tXX = 0, tYY = 0, tXY = 0;
    for (let t = 0; t < nz; ++t) { const o = k0 * nz + t; tA += SA[o]; tX += SXm[o]; tY += SYm[o]; tXX += SXX[o]; tYY += SYY[o]; tXY += SXY[o]; }
    let cdx = 1, cdy = 0;
    if (tA > 0) {
      const mx = tX / tA, my = tY / tA, sxx = tXX - tA * mx * mx, syy = tYY - tA * my * my, sxy = tXY - tA * mx * my;
      const ang = Math.abs(sxx - syy) < 1e-6 * (sxx + syy) && Math.abs(sxy) < 1e-6 * (sxx + syy) ? 0 : 0.5 * Math.atan2(2 * sxy, sxx - syy);
      cdx = -Math.sin(ang); cdy = Math.cos(ang);
      if (cdx < 0 || (cdx === 0 && cdy < 0)) { cdx = -cdx; cdy = -cdy; }
    }
    let vol = 0, pk = 0, s0 = 0, s1 = 0, s2 = 0;
    for (let t = 0; t < nz; ++t) {
      const o = k0 * nz + t, A = SA[o];
      if (A <= 0) { Iz[t] = 0; continue; }
      const cx = SXm[o] / A, cy = SYm[o] / A;
      const ix2 = SYY[o] - A * cy * cy, iy2 = SXX[o] - A * cx * cx, ixy = SXY[o] - A * cx * cy;
      const half = 0.5 * (ix2 + iy2), rad = Math.sqrt(0.25 * (ix2 - iy2) ** 2 + ixy * ixy);
      Iz[t] = Math.max(half - rad, A * dx * dx / 12) * 1e-12;
      dirX[o] = cdx; dirY[o] = cdy;
      vol += A * dz;
      const zt = (t + 0.5) * dz * 1e-3;
      const v = levL[t] > 0 ? levS[t] / levL[t] : 50;
      const Fd = 0.15 + 0.0015 * v + (levColl[t] ? 1.5 : 0);
      const Fin = sling ? 2 * mat.rho * vol * 1e-9 * (env.accel ?? 5000) * 1e-3 : 0;
      const F = Fd + 0.375 * Fin;
      if (sling && 0.375 * Fin > Fd) { dirX[o] = 0; dirY[o] = 1; }
      const soft = Math.max(1, Math.ceil(1.5 / dz));
      if (Iz[t] > 0) { const q = 1 / (mat.E * Iz[t]); P0[t] = q; }
      else P0[t] = 0;
      const kc = t - soft;
      while (pk <= kc) { const zk = (pk + 0.5) * dz * 1e-3, q = P0[pk]; s0 += q; s1 += q * zk; s2 += q * zk * zk; pk++; }
      let defl = F * dz * 1e-3 * (zt * zt * s0 - 2 * zt * s1 + s2);
      for (let k = Math.max(0, kc + 1); k <= t; ++k) {
        if (Iz[k] <= 0) continue;
        const arm = zt - (k + 0.5) * dz * 1e-3;
        defl += (F * arm * arm * dz * 1e-3) / (mat.E * 0.15 * Iz[k]);
      }
      leanLev[o] = defl * 1000;
      if (leanLev[o] > maxLean) { maxLean = leanLev[o]; leanZ = (t + 0.5) * dz; }
      const Mo = Fd * zt + 0.5 * Fin * zt;
      const Mr = holdMean * Sb * Math.max(0, 1 - pr) + mat.rho * G * vol * 1e-9 * reach * 1e-3;
      if (Mo > 0) {
        const marg = Mr / Mo;
        if (marg < tipMargin) tipMargin = marg;
        if (marg < 1 && tipZ < 0) tipZ = (t + 0.5) * dz;
      }
    }
  }

  let maxCurl = 0, curlZ = 0;
  for (let i = 1; i < n; ++i) {
    if ((type[i] & 0x7f) !== 10) continue;
    const mx = (pos[i * 3] + pos[i * 3 - 3]) / 2, my = (pos[i * 3 + 1] + pos[i * 3 - 2]) / 2, z = pos[i * 3 + 2];
    if (!(z > 0)) continue;
    const ix = Math.floor((mx - x0) / dx), iy = Math.floor((my - y0) / dx), iz = Math.max(0, Math.floor(Math.max(0, z - hL / 2) / dz));
    if (ix < 0 || iy < 0 || ix >= nx || iy >= ny) continue;
    let a = find(ix, iy, iz);
    if (a < 0) a = find(ix, iy, iz - 1);
    let foot = 0;
    if (a >= 0) {
      crack[i] = ZR[a];
      if (KZ[a] < creepTop) { foot = Math.min(1.5, EPSZ[a]); if (foot > maxFoot) maxFoot = foot; }
    }
    if (curl[i] > maxCurl) { maxCurl = curl[i]; curlZ = z; }
    const ci = compOf[iy * nx + ix], k0 = ci >= 0 ? slot[ci] : -1;
    let lx = 0, ly = 0;
    if (k0 >= 0 && iz < nz) {
      const o = k0 * nz + iz;
      lean[i] = leanLev[o];
      lx = leanLev[o] * dirX[o]; ly = leanLev[o] * dirY[o];
    }
    disp[i * 3] = lx; disp[i * 3 + 1] = ly;
    disp[i * 3 + 2] = liftMean[i] + curlMean[i] - sag[i] - foot * 0.3;
  }

  for (let i = n - 1, cx = 0, cy = 0, cz = 0; i >= 1; --i) {
    if ((type[i] & 0x7f) === 10 && pos[i * 3 + 2] > 0) { cx = disp[i * 3]; cy = disp[i * 3 + 1]; cz = disp[i * 3 + 2]; }
    else { disp[i * 3] = cx; disp[i * 3 + 1] = cy; disp[i * 3 + 2] = cz; }
  }

  const tCum = new Float32Array(n);
  for (let i = 1, acc = 0; i < n; ++i) { acc += time[i]; tCum[i] = acc; }
  const ckW = new Float32Array(ckList.length * ncol), ckC = new Uint8Array(ckList.length * ncol);
  ckList.forEach((ck, k) => { ckW.set(ck.w, k * ncol); ckC.set(ck.c, k * ncol); });
  const timeline: Timeline = {
    frameT: Float32Array.from(frameTs), frameOff: Int32Array.from(frameOffs), frameData: frameBuf.slice(0, frameLen),
    tCum, vox: voxM, tExit: tExitM, tEq: tEqM, tau: tauM, ckT: Float32Array.from(ckList.map((c) => c.t)), ckW, ckC, colM, ncol,
  };

  const layerGloss = new Map<number, [number, number, number]>();
  for (let i = 1; i < n; ++i) {
    if ((type[i] & 0x7f) !== 10) continue;
    const x = pos[i * 3], y = pos[i * 3 + 1], z = pos[i * 3 + 2];
    const px = pos[i * 3 - 3], py = pos[i * 3 - 2];
    const len = Math.hypot(x - px, y - py);
    if (len <= 0) continue;
    const w = inp.width[i] > 0 ? inp.width[i] : 0.45;
    const nxv = -(y - py) / len, nyv = (x - px) / len;
    const mx = (x + px) / 2, my = (y + py) / 2;
    let open = false;
    for (let sgn = -1; sgn <= 1; sgn += 2) {
      const ci = Math.floor((mx + sgn * nxv * (w * 0.5 + df) - fx0) / df), cj = Math.floor((my + sgn * nyv * (w * 0.5 + df) - fy0) / df);
      if (ci < 0 || cj < 0 || ci >= fx || cj >= fy || zTop[cj * fx + ci] < z - inp.height[i]) open = true;
    }
    if (!open) continue;
    exposed[i] = 1;
    const ly = inp.layer[i];
    const g = layerGloss.get(ly) ?? [0, 0, z];
    g[0] += sheen[i] * len; g[1] += len; g[2] = z;
    layerGloss.set(ly, g);
  }
  const gl = [...layerGloss.entries()].filter(([, g]) => g[1] > 5).sort((a, b) => a[0] - b[0]);
  let glossJump = 0, glossJumpZ = 0, glossLayer = -1;
  for (let k = 3; k + 3 < gl.length; ++k) {
    let a = 0, b = 0;
    for (let j = 1; j <= 3; ++j) { a += gl[k - j][1][0] / gl[k - j][1][1]; b += gl[k + j - 1][1][0] / gl[k + j - 1][1][1]; }
    const d = Math.abs(a - b) / 3;
    if (d > glossJump) { glossJump = d; glossJumpZ = gl[k][1][2]; glossLayer = gl[k][0]; }
  }

  let hotLayers: [number, number] | null = null;
  for (const [ly, [all, hot]] of [...hotByLayer.entries()].sort((a, b) => a[0] - b[0])) {
    if (all < 8 || hot / all < 0.25) continue;
    hotLayers = hotLayers ? [hotLayers[0], ly] : [ly, ly];
  }
  let sagLayers: [number, number] | null = null;
  for (let i = 1; i < n; ++i) {
    if ((type[i] & 0x7f) !== 10 || sag[i] < 0.1) continue;
    const ly = inp.layer[i];
    sagLayers = sagLayers ? [Math.min(sagLayers[0], ly), Math.max(sagLayers[1], ly)] : [ly, ly];
  }

  let maxString = 0, stringCount = 0;
  for (let i = 1; i < n; ++i) if (string[i] > 0) { if (string[i] > maxString) maxString = string[i]; if (string[i] > 0.5) stringCount++; }

  return {
    thermal, warp, sag, sheen, string, curl, weld, crack, flow, lean, disp, exposed, hotLayers, sagLayers, glossLayer, timeline,
    stats: {
      ms: performance.now() - t0, voxels: nv, steps, dx, dz, samples, peakSub: MS[4], hotShare: extrCount ? hotCount / extrCount : 0,
      maxWarp, holdRatio, warpX, warpY, warpOnsetZ, maxSag, sagX, sagY, sagZ, glossJump, glossJumpZ, maxString, stringCount, printTime: ttot,
      maxCurl, curlZ, collideZ, collisions: collMoves + collisions, minWeld, crackRisk, crackZ, maxLean, leanZ, tipZ, tipMargin, maxFoot,
      starve: MS[5], starveShare: MS[7] > 0 ? MS[6] / MS[7] : 0, bulge: MS[8],
      bbox: [bx0, by0, 0, bx1, by1, bz1],
    },
  };
}
