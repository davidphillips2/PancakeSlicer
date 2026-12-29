import { BLOCK, MoveType, ROLE_COUNT, chunkBytes, chunkOn, type ChunkStats, type LabelStat, type LayerRun, type MoveChunk, type RangeBuckets, type RangeStat, type States } from './format';

const LOD1_TOL2 = 0.05 * 0.05;
const LOD2_TOL2 = 0.35 * 0.35;
const CUSTOM_ROLE = 18;

const emptyStat = (): RangeStat => ({ min: Infinity, max: -Infinity, count: 0 });

export function emptyRangeBuckets(): RangeBuckets {
  return {
    height: emptyStat(), widthMain: emptyStat(), widthCustom: emptyStat(),
    flowMain: emptyStat(), flowCustom: emptyStat(),
    actualFlowMain: emptyStat(), actualFlowCustom: emptyStat(),
    fan: emptyStat(), temperature: emptyStat(), shell: emptyStat(), beadHeight: emptyStat(), pa: emptyStat(),
    speedExt: emptyStat(), speedTravel: emptyStat(), speedWipe: emptyStat(),
    actualSpeedExt: emptyStat(), actualSpeedTravel: emptyStat(), actualSpeedWipe: emptyStat(),
    accelExt: emptyStat(), accelTravel: emptyStat(), accelWipe: emptyStat(),
    jerkExt: emptyStat(), jerkTravel: emptyStat(), jerkWipe: emptyStat(),
  };
}

function addStat(r: RangeStat, v: number) {
  v = Math.fround(v);
  if (v !== r.min && v !== r.max) ++r.count;
  if (v < r.min) r.min = v;
  if (v > r.max) r.max = v;
}

export function mergeRangeStat(dst: RangeStat, src: RangeStat) {
  if (!(src.max >= src.min)) return;
  if (!(dst.max >= dst.min)) {
    dst.min = src.min;
    dst.max = src.max;
    dst.count = src.count;
    return;
  }
  const extra = (src.min !== dst.min && src.min !== dst.max ? 1 : 0) + (src.max !== dst.min && src.max !== dst.max && src.max !== src.min ? 1 : 0);
  dst.count = Math.max(dst.count, src.count, dst.count + extra);
  if (src.min < dst.min) dst.min = src.min;
  if (src.max > dst.max) dst.max = src.max;
}

export function mergeRangeBuckets(dst: RangeBuckets, src: RangeBuckets) {
  for (const k of Object.keys(dst) as (keyof RangeBuckets)[]) mergeRangeStat(dst[k], src[k]);
}

function roundToBin(value: number): number {
  if (value >= 0.095) return Math.floor(value * 100 + 0.5) / 100;
  if (value >= 0.0095) return Math.floor(value * 1000 + 0.5) / 1000;
  if (value >= 0.00095) return Math.floor(value * 10000 + 0.5) / 10000;
  if (value >= 0.000095) return Math.floor(value * 100000 + 0.5) / 100000;
  return Math.floor(value * 1000000 + 0.5) / 1000000;
}

let scratchDe = new Float32Array(0);
let scratchLayer = new Uint32Array(0);

export function allocChunk(start: number, count: number, extended: boolean, oriented: boolean, stateCount: number, recycled?: ArrayBuffer): MoveChunk {
  const need = chunkBytes(count, extended, oriented, stateCount);
  const buffer = recycled && recycled.byteLength >= need ? recycled : new ArrayBuffer(need);
  if (scratchDe.length < count) scratchDe = new Float32Array(count);
  if (scratchLayer.length < count) scratchLayer = new Uint32Array(count);
  return chunkOn(buffer, start, count, extended, oriented, stateCount, scratchDe.subarray(0, count), scratchLayer.subarray(0, count));
}

let keepBuf = new Uint8Array(BLOCK + 2);
let stackBuf = new Int32Array(BLOCK * 2);
let keptVerts = new Int32Array(BLOCK + 2);
let out1Buf = new Uint32Array(BLOCK * 2);
let out2Buf = new Uint32Array(BLOCK * 2);

const near = (a: number, b: number) => a === b || Math.abs(a - b) <= 0.05 * Math.max(Math.abs(a), Math.abs(b));

export function buildChunkGeometry(c: MoveChunk, prev: [number, number, number]): {
  lod1: Uint32Array;
  lod1Blocks: Uint32Array;
  lod2: Uint32Array;
  lod2Blocks: Uint32Array;
  blockBoxes: Float32Array;
} {
  const count = c.count, start = c.start;
  const numBlocks = Math.ceil(count / BLOCK);
  const lod1Blocks = new Uint32Array(numBlocks * 2);
  const lod2Blocks = new Uint32Array(numBlocks * 2);
  const blockBoxes = new Float32Array(numBlocks * 7);
  if (out1Buf.length < count * 2) out1Buf = new Uint32Array(count * 2);
  if (out2Buf.length < count * 2) out2Buf = new Uint32Array(count * 2);
  const out1 = out1Buf, out2 = out2Buf;
  let n1 = 0, n2 = 0;

  const P = c.pos, typeArr = c.type, roleArr = c.role, extArr = c.extruder, cpArr = c.cp;
  const oriArr = c.orientation, hasOri = oriArr.length > 0;
  const layArr = c.layer, stArr = c.state, feedArr = c.feed, wArr = c.width, hArr = c.height, mm3Arr = c.mm3;
  const px0 = prev[0], py0 = prev[1], pz0 = prev[2];
  const keep = keepBuf, stack = stackBuf, kv = keptVerts;

  for (let b0 = 0, bi = 0; b0 < count; b0 += BLOCK, ++bi) {
    const b1 = Math.min(count, b0 + BLOCK);
    let loX = Infinity, loY = Infinity, loZ = Infinity;
    let hiX = -Infinity, hiY = -Infinity, hiZ = -Infinity;
    let pad = 0;
    const sStart = b0 === 0 && start === 0 ? 1 : b0;
    if (b0 > 0) {
      const po = (b0 - 1) * 3;
      const vx = P[po], vy = P[po + 1], vz = P[po + 2];
      loX = hiX = vx; loY = hiY = vy; loZ = hiZ = vz;
    } else if (start > 0) {
      loX = hiX = px0; loY = hiY = py0; loZ = hiZ = pz0;
    }
    for (let s = sStart; s < b1; ++s) {
      if ((typeArr[s] & 0x7f) === MoveType.Noop) continue;
      const o = s * 3;
      const vx = P[o], vy = P[o + 1], vz = P[o + 2];
      if (vx < loX) loX = vx;
      if (vx > hiX) hiX = vx;
      if (vy < loY) loY = vy;
      if (vy > hiY) hiY = vy;
      if (vz < loZ) loZ = vz;
      if (vz > hiZ) hiZ = vz;
      const w = wArr[s];
      if (w > pad) pad = w;
    }
    const bo = bi * 7;
    blockBoxes[bo] = loX; blockBoxes[bo + 1] = loY; blockBoxes[bo + 2] = loZ;
    blockBoxes[bo + 3] = hiX; blockBoxes[bo + 4] = hiY; blockBoxes[bo + 5] = hiZ;
    blockBoxes[bo + 6] = pad;

    lod1Blocks[bi * 2] = n1 >> 1;
    lod2Blocks[bi * 2] = n2 >> 1;
    let i = b0;
    while (i < b1) {
      const t = typeArr[i] & 0x7f;
      if ((t !== MoveType.Extrude && t !== MoveType.Travel && t !== MoveType.Wipe) || start + i <= 1) { ++i; continue; }
      const r0 = roleArr[i], e0 = extArr[i], cp0 = cpArr[i], l0 = layArr[i], st0 = stArr[i];
      const f0 = feedArr[i], w0 = wArr[i], h0 = hArr[i], m0 = mm3Arr[i];
      let j = i + 1;
      while (j < b1 && (typeArr[j] & 0x7f) === t && roleArr[j] === r0 && extArr[j] === e0 && cpArr[j] === cp0 &&
        layArr[j] === l0 && stArr[j] === st0 && feedArr[j] === f0 &&
        near(wArr[j], w0) && near(hArr[j], h0) && near(mm3Arr[j], m0) &&
        (!hasOri || (Math.abs(oriArr[j * 3] - oriArr[i * 3]) <= 0.1 && Math.abs(oriArr[j * 3 + 1] - oriArr[i * 3 + 1]) <= 0.1 && Math.abs(oriArr[j * 3 + 2] - oriArr[i * 3 + 2]) <= 0.1))) {
        ++j;
      }
      const va = start + i - 1, vb = start + j - 1;
      const span = vb - va;
      if (span === 1) {
        out1[n1++] = va; out1[n1++] = vb;
        out2[n2++] = va; out2[n2++] = vb;
        i = j;
        continue;
      }
      keep.fill(0, 0, span + 1);
      keep[0] = 1;
      keep[span] = 1;
      let sp = 0;
      stack[sp++] = va; stack[sp++] = vb;
      while (sp > 0) {
        const e = stack[--sp], s = stack[--sp];
        if (e - s < 2) continue;
        const so = (s - start) * 3, eo = (e - start) * 3;
        const ax = s < start ? px0 : P[so], ay = s < start ? py0 : P[so + 1], az = s < start ? pz0 : P[so + 2];
        const dx = P[eo] - ax, dy = P[eo + 1] - ay, dz = P[eo + 2] - az;
        const l2 = dx * dx + dy * dy + dz * dz;
        let worst = -1, wd = LOD1_TOL2;
        for (let v = s + 1; v < e; ++v) {
          const vo = (v - start) * 3;
          const qx = P[vo] - ax, qy = P[vo + 1] - ay, qz = P[vo + 2] - az;
          let tt = l2 > 0 ? (qx * dx + qy * dy + qz * dz) / l2 : 0;
          if (tt < 0) tt = 0; else if (tt > 1) tt = 1;
          const ex = qx - tt * dx, ey = qy - tt * dy, ez = qz - tt * dz;
          const d = ex * ex + ey * ey + ez * ez;
          if (d > wd) { wd = d; worst = v; }
        }
        if (worst >= 0) {
          keep[worst - va] = 1;
          stack[sp++] = s; stack[sp++] = worst;
          stack[sp++] = worst; stack[sp++] = e;
        }
      }
      let kn = 0;
      kv[kn++] = va;
      let last = va;
      for (let k = 1; k <= span; ++k) {
        if (keep[k]) {
          const v = va + k;
          out1[n1++] = last; out1[n1++] = v;
          kv[kn++] = v;
          last = v;
        }
      }
      if (kn <= 2) {
        out2[n2++] = va; out2[n2++] = vb;
      } else {
        keep.fill(0, 0, kn);
        keep[0] = 1;
        keep[kn - 1] = 1;
        sp = 0;
        stack[sp++] = 0; stack[sp++] = kn - 1;
        while (sp > 0) {
          const ei = stack[--sp], si = stack[--sp];
          if (ei - si < 2) continue;
          const sv = kv[si], ev = kv[ei];
          const so = (sv - start) * 3, eo = (ev - start) * 3;
          const ax = sv < start ? px0 : P[so], ay = sv < start ? py0 : P[so + 1], az = sv < start ? pz0 : P[so + 2];
          const dx = P[eo] - ax, dy = P[eo + 1] - ay, dz = P[eo + 2] - az;
          const l2 = dx * dx + dy * dy + dz * dz;
          let worst = -1, wd = LOD2_TOL2;
          for (let ki = si + 1; ki < ei; ++ki) {
            const v = kv[ki], vo = (v - start) * 3;
            const qx = P[vo] - ax, qy = P[vo + 1] - ay, qz = P[vo + 2] - az;
            let tt = l2 > 0 ? (qx * dx + qy * dy + qz * dz) / l2 : 0;
            if (tt < 0) tt = 0; else if (tt > 1) tt = 1;
            const ex = qx - tt * dx, ey = qy - tt * dy, ez = qz - tt * dz;
            const d = ex * ex + ey * ey + ez * ez;
            if (d > wd) { wd = d; worst = ki; }
          }
          if (worst >= 0) {
            keep[worst] = 1;
            stack[sp++] = si; stack[sp++] = worst;
            stack[sp++] = worst; stack[sp++] = ei;
          }
        }
        let last2 = va;
        for (let ki = 1; ki < kn; ++ki) {
          if (keep[ki]) {
            const v = kv[ki];
            out2[n2++] = last2; out2[n2++] = v;
            last2 = v;
          }
        }
      }
      i = j;
    }
    lod1Blocks[bi * 2 + 1] = n1 >> 1;
    lod2Blocks[bi * 2 + 1] = n2 >> 1;
  }

  return {
    lod1: out1.slice(0, n1),
    lod1Blocks,
    lod2: out2.slice(0, n2),
    lod2Blocks,
    blockBoxes,
  };
}

export function summarizeChunk(c: MoveChunk, states: States, shellLayers: boolean): ChunkStats {
  const count = c.count, start = c.start;
  const pos = c.pos, typeArr = c.type, roleArr = c.role, extArr = c.extruder, cpArr = c.cp;
  const deArr = c.de, feedArr = c.feed, wArr = c.width, hArr = c.height, mm3Arr = c.mm3;
  const timeArr = c.time, stArr = c.state, layArr = c.layer, actArr = c.actual, clrArr = c.clearance;
  const ext = actArr.length > 0;

  const roleTime = new Float64Array(ROLE_COUNT);
  const roleFilament = new Float64Array(ROLE_COUNT);
  const roleFilamentByExtruder: (Float64Array | undefined)[] = [];
  const filamentMm: number[] = [];
  const labelMap = new Map<number, LabelStat>();
  let travelTime = 0, postPrintTravelTime = 0, hasPrint = false, totalTime = 0;
  let minX = Infinity, minY = Infinity, minZ = Infinity;
  let maxX = -Infinity, maxY = -Infinity, maxZ = -Infinity;
  const opts: number[] = [];
  const retIds: number[] = [];
  const retDe: number[] = [];
  const runs: LayerRun[] = [];
  const ranges = emptyRangeBuckets();
  let hasClearance = false, hasExtruder = false, hasCp = false;
  let curRun: LayerRun | null = null;
  let curLayerId = -1, curShell = 0xff;
  let lastH = NaN, lastBeadH = NaN, lastWMain = NaN, lastFlowMain = NaN, lastActFlowMain = NaN;
  let lastWCustom = NaN, lastFlowCustom = NaN, lastActFlowCustom = NaN;
  let lastFeedExt = NaN, lastActExt = NaN, lastExtSt = -1;
  let lastFeedTrv = NaN, lastActTrv = NaN, lastTrvSt = -1;
  let lastFeedWipe = NaN, lastActWipe = NaN, lastWipeSt = -1;

  for (let i = 0; i < count; ++i) {
    const v = start + i;
    const rawType = typeArr[i], t = rawType & 0x7f, st = stArr[i];
    if (extArr[i] !== 0) hasExtruder = true;
    if (cpArr[i] !== 0) hasCp = true;
    if (ext && !hasClearance && !Number.isNaN(clrArr[i])) hasClearance = true;

    if (v === 0) {
      layArr[i] = 0;
      continue;
    }

    const layerId = layArr[i];
    const sh = states.shell[st];
    let z = states.printZ[st] ?? 0;
    if (z <= 0 && t === MoveType.Extrude && sh === 0xff) z = pos[i * 3 + 2];
    const hasExtZ = t === MoveType.Extrude && roleArr[i] !== CUSTOM_ROLE;
    const extZ = hasExtZ ? pos[i * 3 + 2] : 0;
    const curved = shellLayers && sh !== 0xff;
    if (!curRun || curLayerId !== layerId || (curved && sh !== curShell)) {
      curRun = { id: layerId, shell: curved ? sh : 0xff, first: v, z: curved ? (hasExtZ ? extZ : 0) : z, extZ, hasExtZ, time: 0, colorPrintOpt: false };
      runs.push(curRun);
      curLayerId = layerId;
    } else {
      if (curved ? (hasExtZ && extZ > curRun.z) : z > curRun.z) curRun.z = curved ? extZ : z;
      if (hasExtZ) { curRun.extZ = extZ; curRun.hasExtZ = true; }
    }
    if (curved) curShell = sh;
    layArr[i] = runs.length - 1;

    const dt = timeArr[i];
    curRun.time += dt;
    totalTime += dt;

    const label = states.label[st];
    const r = roleArr[i];
    if (label >= 0 && r !== 12 && r !== 17 && r !== 18) {
      let own = labelMap.get(label);
      if (!own) labelMap.set(label, (own = { label, timeS: 0, mmByExtruder: [], box: [Infinity, Infinity, -Infinity, -Infinity] }));
      own.timeS += dt;
      if (t === MoveType.Extrude) {
        if (!(rawType & 0x80)) {
          const e = extArr[i];
          own.mmByExtruder[e] = (own.mmByExtruder[e] ?? 0) + deArr[i];
        }
        const ox = pos[i * 3], oy = pos[i * 3 + 1], b = own.box;
        if (ox < b[0]) b[0] = ox;
        if (oy < b[1]) b[1] = oy;
        if (ox > b[2]) b[2] = ox;
        if (oy > b[3]) b[3] = oy;
      }
    }

    if (t === MoveType.Extrude) {
      if (r !== 0 && r !== CUSTOM_ROLE) hasPrint = true;
      roleTime[r] += dt;
      if (!(rawType & 0x80)) {
        const de = deArr[i];
        roleFilament[r] += de;
        const e = extArr[i];
        let rf = roleFilamentByExtruder[e];
        if (!rf) roleFilamentByExtruder[e] = rf = new Float64Array(ROLE_COUNT);
        rf[r] += de;
        filamentMm[e] = (filamentMm[e] ?? 0) + de;
      }
      const o = i * 3;
      const vx = pos[o], vy = pos[o + 1], vz = pos[o + 2];
      if (vx < minX) minX = vx; if (vx > maxX) maxX = vx;
      if (vy < minY) minY = vy; if (vy > maxY) maxY = vy;
      if (vz < minZ) minZ = vz; if (vz > maxZ) maxZ = vz;

      const h = hArr[i], w = wArr[i], f = feedArr[i], m = mm3Arr[i];
      if (h !== lastH) {
        lastH = h;
        addStat(ranges.height, roundToBin(h));
      }
      const flow = m * f;
      if (r !== CUSTOM_ROLE) {
        if (w !== lastWMain) { lastWMain = w; addStat(ranges.widthMain, roundToBin(w)); }
        if (flow !== lastFlowMain) { lastFlowMain = flow; addStat(ranges.flowMain, roundToBin(flow)); }
        if (ext) {
          const af = m * actArr[i];
          if (af !== lastActFlowMain) { lastActFlowMain = af; addStat(ranges.actualFlowMain, roundToBin(af)); }
        }
      } else {
        if (w !== lastWCustom) { lastWCustom = w; addStat(ranges.widthCustom, roundToBin(w)); }
        if (flow !== lastFlowCustom) { lastFlowCustom = flow; addStat(ranges.flowCustom, roundToBin(flow)); }
        if (ext) {
          const af = m * actArr[i];
          if (af !== lastActFlowCustom) { lastActFlowCustom = af; addStat(ranges.actualFlowCustom, roundToBin(af)); }
        }
      }
      if (st !== lastExtSt) {
        lastExtSt = st;
        addStat(ranges.fan, roundToBin(states.fan[st]));
        addStat(ranges.temperature, roundToBin(states.temp[st]));
        if (sh !== 0xff) addStat(ranges.shell, sh);
        const pa = states.pa[st];
        if (pa >= 0) addStat(ranges.pa, pa);
        addStat(ranges.accelExt, states.accel[st]);
        addStat(ranges.jerkExt, states.jerk[st]);
      }
      if (sh !== 0xff && h !== lastBeadH) {
        lastBeadH = h;
        addStat(ranges.beadHeight, roundToBin(h));
      }
      if (f !== lastFeedExt) { lastFeedExt = f; addStat(ranges.speedExt, f); }
      if (ext && actArr[i] !== lastActExt) { lastActExt = actArr[i]; addStat(ranges.actualSpeedExt, lastActExt); }
    } else if (t === MoveType.Travel) {
      travelTime += dt;
      if (hasPrint) postPrintTravelTime += dt;
      const f = feedArr[i];
      if (f !== lastFeedTrv) { lastFeedTrv = f; addStat(ranges.speedTravel, f); }
      if (ext && actArr[i] !== lastActTrv) { lastActTrv = actArr[i]; addStat(ranges.actualSpeedTravel, lastActTrv); }
      if (st !== lastTrvSt) {
        lastTrvSt = st;
        addStat(ranges.accelTravel, states.accel[st]);
        addStat(ranges.jerkTravel, states.jerk[st]);
      }
    } else if (t === MoveType.Wipe) {
      if (deArr[i] < 0) { retIds.push(v); retDe.push(deArr[i]); }
      const f = feedArr[i];
      if (f !== lastFeedWipe) { lastFeedWipe = f; addStat(ranges.speedWipe, f); }
      if (ext && actArr[i] !== lastActWipe) { lastActWipe = actArr[i]; addStat(ranges.actualSpeedWipe, lastActWipe); }
      if (st !== lastWipeSt) {
        lastWipeSt = st;
        addStat(ranges.accelWipe, states.accel[st]);
        addStat(ranges.jerkWipe, states.jerk[st]);
      }
    } else if (t >= MoveType.Retract && t <= MoveType.CustomGCode) {
      opts.push(v);
      if (t === MoveType.Retract || t === MoveType.Unretract) { retIds.push(v); retDe.push(deArr[i]); }
      if (t === MoveType.PausePrint || t === MoveType.CustomGCode) curRun.colorPrintOpt = true;
    }
  }

  return {
    roleTime,
    roleFilament,
    roleFilamentByExtruder,
    travelTime,
    postPrintTravelTime,
    hasPrint,
    labelStats: [...labelMap.values()],
    filamentMm,
    bboxMin: [minX, minY, minZ],
    bboxMax: [maxX, maxY, maxZ],
    optionIds: Uint32Array.from(opts),
    retractIds: Uint32Array.from(retIds),
    retractDe: Float32Array.from(retDe),
    layerRuns: runs,
    ranges,
    hasClearance,
    hasExtruder,
    hasCp,
    totalTime,
  };
}
