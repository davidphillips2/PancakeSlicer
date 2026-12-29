import { timeInteraction } from '../interaction-metrics';
import { CUM_TIME_STRIDE, MoveType, ROLE_COUNT, allocStateArray, putStates, readStatistics, type ChunkStats, type Header, type LabelStat, type LayerRec, type MoveChunk, type RangeBuckets, type StateArray, type States, type StreamMeta } from './format';
import { emptyRangeBuckets, mergeRangeBuckets } from './lod';
import type { WorkerIn, WorkerOut } from './loader.worker';
import type { SegWorkerIn, SegWorkerOut } from './segment.worker';
import { findVisibleLines, type VisibleLines } from './visible-lines';

export const TEX_WIDTH = 4096;

export interface PendingGeometry {
  start: number;
  count: number;
  lod1: Uint32Array;
  lod1Blocks: Uint32Array;
  lod2: Uint32Array;
  lod2Blocks: Uint32Array;
  blockBoxes: Float32Array;
}

export class PreviewData {
  sourceUrl?: string;
  header: Header | null = null;
  states: States | null = null;
  n = 0;
  loaded = 0;
  done = false;
  error: string | null = null;
  bytes = 0;
  bytesTotal = 0;
  loadMs = 0;
  layerTableMatches = true;
  meta: StreamMeta = {};
  layers: LayerRec[] = [];
  layerEnd: number[] = [];
  layerTimes: number[] = [];
  colorPrintOptionLayers = new Set<number>();

  pos = new Float32Array(0);
  type = new Uint8Array(0);
  role = new Uint8Array(0);
  extruder = new Uint8Array(0);
  cp = new Uint8Array(0);
  orientation = new Float32Array(0);
  actual = new Float32Array(0);
  clearance = new Float32Array(0);
  feed = new Float32Array(0);
  width = new Float32Array(0);
  height = new Float32Array(0);
  mm3 = new Float32Array(0);
  time = new Float32Array(0);
  cumTimeBlocks = new Float64Array(0);
  totalElapsed = 0;
  state: StateArray = new Uint8Array(0);
  gcode = new Uint32Array(0);
  slope: Float32Array | null = null;
  private slopeLoaded = 0;
  visibleLines: VisibleLines | null = null;

  lodCount = 0;
  lod2Count = 0;
  chunkEnds: number[] = [];
  pendingGeom: PendingGeometry[] = [];
  rangeBuckets: RangeBuckets = emptyRangeBuckets();
  private vgcodeZ: number[] = [];
  private lastLayerId = -1;
  private lastShell = 0xff;
  private shellLayers = false;

  roleTime = new Float64Array(ROLE_COUNT);
  roleFilament = new Float64Array(ROLE_COUNT);
  roleFilamentByExtruder: Float64Array[] = [];
  travelTime = 0;
  private printing = false;
  labelStats = new Map<number, LabelStat>();
  filamentMm: number[] = [];
  bbox = { min: [Infinity, Infinity, Infinity], max: [-Infinity, -Infinity, -Infinity] };
  optionIds: number[] = [];
  retractIds: number[] = [];
  retractDe: number[] = [];

  statistics(record?: Record<string, unknown>) {
    return readStatistics(record?.statistics) ?? this.meta.statistics;
  }

  get rows() {
    return Math.max(1, Math.ceil(this.n / TEX_WIDTH));
  }

  onHeader(h: Header, states: States, total: number, shellLayers = false) {
    const restarted = !!this.header;
    if (restarted) Object.assign(this, new PreviewData(), { sourceUrl: this.sourceUrl, meta: this.meta });
    this.header = h;
    this.states = states;
    this.n = h.moveCount;
    this.bytesTotal = total;
    this.shellLayers = shellLayers;
    const n = h.moveCount;
    this.pos = new Float32Array(n * 3);
    this.type = new Uint8Array(n);
    this.role = new Uint8Array(n);
    this.extruder = new Uint8Array(0);
    this.cp = new Uint8Array(0);
    this.orientation = new Float32Array(h.oriented ? n * 3 : 0);
    this.actual = new Float32Array(h.extended ? n : 0);
    this.clearance = new Float32Array(0);
    this.feed = new Float32Array(n);
    this.width = new Float32Array(n);
    this.height = new Float32Array(n);
    this.mm3 = new Float32Array(n);
    this.time = new Float32Array(n);
    this.cumTimeBlocks = new Float64Array(Math.ceil(n / CUM_TIME_STRIDE) + 1);
    this.totalElapsed = 0;
    this.state = allocStateArray(n, h.stateCount);
    this.gcode = new Uint32Array(n);
    this.rangeBuckets = emptyRangeBuckets();
    this.vgcodeZ = [];
    this.lastLayerId = -1;
    this.lastShell = 0xff;
  }

  onChunk(c: MoveChunk, stats: ChunkStats, lod1: Uint32Array, lod1Blocks: Uint32Array, lod2: Uint32Array, lod2Blocks: Uint32Array, blockBoxes: Float32Array) {
    const finishTiming = timeInteraction('preview-chunk');
    const s = c.start, count = c.count, end = s + count;
    this.pos.set(c.pos, s * 3);
    this.type.set(c.type, s);
    this.role.set(c.role, s);
    if (stats.hasExtruder) {
      if (!this.extruder.length) this.extruder = new Uint8Array(this.n);
      this.extruder.set(c.extruder, s);
    }
    if (stats.hasCp) {
      if (!this.cp.length) this.cp = new Uint8Array(this.n);
      this.cp.set(c.cp, s);
    }
    if (c.orientation.length) this.orientation.set(c.orientation, s * 3);
    if (c.actual.length) this.actual.set(c.actual, s);
    if (stats.hasClearance) {
      if (!this.clearance.length) {
        this.clearance = new Float32Array(this.n);
        this.clearance.fill(NaN);
      }
      this.clearance.set(c.clearance, s);
    }
    this.feed.set(c.feed, s);
    this.width.set(c.width, s);
    this.height.set(c.height, s);
    this.mm3.set(c.mm3, s);
    this.time.set(c.time, s);
    this.state.set(c.state, s);
    this.gcode.set(c.gcode, s);
    const runs = stats.layerRuns;
    for (let r = 0; r < runs.length; ++r) {
      const run = runs[r];
      const last = this.layers[this.layers.length - 1];
      const curved = this.shellLayers && run.shell !== 0xff;
      let idx: number;
      if (!last || this.lastLayerId !== run.id || (curved && run.shell !== this.lastShell)) {
        idx = this.layers.length;
        this.layers.push({ id: this.shellLayers ? idx : run.id, first: run.first, z: run.z });
        this.vgcodeZ.push(run.hasExtZ ? run.extZ : 0);
        this.layerTimes.push(run.time);
        this.lastLayerId = run.id;
        if (curved) this.lastShell = run.shell;
      } else {
        idx = this.layers.length - 1;
        if (run.z > last.z) last.z = run.z;
        if (run.hasExtZ) this.vgcodeZ[idx] = run.extZ;
        this.layerTimes[idx] = (this.layerTimes[idx] ?? 0) + run.time;
        if (curved) this.lastShell = run.shell;
      }
      if (run.colorPrintOpt) this.colorPrintOptionLayers.add(idx);
    }

    let acc = this.totalElapsed;
    const timeArr = this.time, blocks = this.cumTimeBlocks;
    let i = Math.max(1, s);
    while (i < end) {
      const blk = Math.floor(i / CUM_TIME_STRIDE);
      const blkEnd = Math.min(end, (blk + 1) * CUM_TIME_STRIDE);
      for (; i < blkEnd; ++i) acc += timeArr[i];
      blocks[blk + 1] = acc;
    }
    this.totalElapsed = acc;

    for (let r = 0; r < ROLE_COUNT; ++r) {
      this.roleTime[r] += stats.roleTime[r];
      this.roleFilament[r] += stats.roleFilament[r];
    }
    for (let e = 0; e < stats.roleFilamentByExtruder.length; ++e) {
      const src = stats.roleFilamentByExtruder[e];
      if (!src) continue;
      const dst = this.roleFilamentByExtruder[e] ??= new Float64Array(ROLE_COUNT);
      for (let r = 0; r < ROLE_COUNT; ++r) dst[r] += src[r];
    }
    for (let e = 0; e < stats.filamentMm.length; ++e) {
      if (stats.filamentMm[e]) this.filamentMm[e] = (this.filamentMm[e] ?? 0) + stats.filamentMm[e];
    }
    if (this.printing) {
      this.travelTime += stats.travelTime;
    } else if (stats.hasPrint) {
      this.printing = true;
      this.travelTime += stats.postPrintTravelTime;
    }
    for (const ls of stats.labelStats) {
      const dst = this.labelStats.get(ls.label);
      if (!dst) {
        this.labelStats.set(ls.label, {
          label: ls.label,
          timeS: ls.timeS,
          mmByExtruder: ls.mmByExtruder.slice(),
          box: [ls.box[0], ls.box[1], ls.box[2], ls.box[3]],
        });
      } else {
        dst.timeS += ls.timeS;
        for (let e = 0; e < ls.mmByExtruder.length; ++e) {
          if (ls.mmByExtruder[e]) dst.mmByExtruder[e] = (dst.mmByExtruder[e] ?? 0) + ls.mmByExtruder[e];
        }
        if (ls.box[0] < dst.box[0]) dst.box[0] = ls.box[0];
        if (ls.box[1] < dst.box[1]) dst.box[1] = ls.box[1];
        if (ls.box[2] > dst.box[2]) dst.box[2] = ls.box[2];
        if (ls.box[3] > dst.box[3]) dst.box[3] = ls.box[3];
      }
    }
    for (let k = 0; k < 3; ++k) {
      if (stats.bboxMin[k] < this.bbox.min[k]) this.bbox.min[k] = stats.bboxMin[k];
      if (stats.bboxMax[k] > this.bbox.max[k]) this.bbox.max[k] = stats.bboxMax[k];
    }
    const opts = stats.optionIds;
    for (let k = 0; k < opts.length; ++k) this.optionIds.push(opts[k]);
    const rIds = stats.retractIds, rDe = stats.retractDe;
    for (let k = 0; k < rIds.length; ++k) { this.retractIds.push(rIds[k]); this.retractDe.push(rDe[k]); }
    mergeRangeBuckets(this.rangeBuckets, stats.ranges);

    this.loaded = end;
    this.chunkEnds.push(end);
    this.lodCount += lod1.length >> 1;
    this.lod2Count += lod2.length >> 1;
    this.pendingGeom.push({ start: s, count, lod1, lod1Blocks, lod2, lod2Blocks, blockBoxes });
    this.setLayers(this.layers);
    finishTiming();
  }

  finalizeLayers(fileLayers: LayerRec[]) {
    const matches = fileLayers.length === this.layers.length &&
      fileLayers.every((l, i) => l.id === this.layers[i].id && l.first === this.layers[i].first);
    this.layerTableMatches = matches;
    const final = matches ? fileLayers : this.layers;
    if (!this.meta.belt_tilt_angle && final.some((l, i) => i > 0 && final[i - 1].z >= l.z))
      final.forEach((l, i) => (l.z = this.vgcodeZ[i]));
    this.setLayers(final);
  }

  elapsedAt(index: number): number {
    if (index <= 0 || this.loaded === 0) return 0;
    const clamped = Math.min(index, this.loaded - 1);
    const blk = Math.floor(clamped / CUM_TIME_STRIDE);
    let acc = this.cumTimeBlocks[blk];
    const start = Math.max(1, blk * CUM_TIME_STRIDE);
    const timeArr = this.time;
    for (let i = start; i <= clamped; ++i) acc += timeArr[i];
    return acc;
  }

  moveAtTime(t: number): number {
    if (this.loaded <= 1) return 1;
    const last = this.loaded - 1;
    if (t <= 0) return 1;
    if (t >= this.totalElapsed) return last;
    const maxBlk = Math.ceil(this.loaded / CUM_TIME_STRIDE);
    let lo = 0, hi = maxBlk;
    while (lo < hi) {
      const mid = (lo + hi) >> 1;
      if (this.cumTimeBlocks[mid] < t) lo = mid + 1; else hi = mid;
    }
    const blk = Math.max(0, lo - 1);
    let acc = this.cumTimeBlocks[blk];
    const start = Math.max(1, blk * CUM_TIME_STRIDE);
    const end = Math.min(last, (blk + 1) * CUM_TIME_STRIDE);
    const timeArr = this.time;
    for (let i = start; i <= end; ++i) {
      acc += timeArr[i];
      if (acc >= t) return i;
    }
    return end;
  }

  layerAt(i: number): number {
    const layers = this.layers;
    if (!layers.length) return 0;
    let lo = 0, hi = layers.length - 1;
    while (lo < hi) {
      const mid = (lo + hi + 1) >> 1;
      if (layers[mid].first <= i) lo = mid; else hi = mid - 1;
    }
    return lo;
  }

  setLayers(layers: LayerRec[]) {
    this.layers = layers;
    this.layerEnd = layers.map((_, i) => (i + 1 < layers.length ? layers[i + 1].first : this.loaded));
  }

  layerSpan(lo: number, hi: number): [number, number] {
    if (!this.layers.length) return [1, 1];
    return [this.layers[lo].first, this.layerEnd[hi]];
  }

  totalTime(mode = 0): number {
    const t = this.meta.estimated_times?.[mode]?.time;
    if (typeof t === 'number' && Number.isFinite(t)) return t;
    let sum = 0;
    for (const v of this.layerTimes) sum += v ?? 0;
    return sum;
  }

  computeVisibleLines() {
    if (this.done) this.visibleLines ??= findVisibleLines(this);
    return this.visibleLines;
  }

  computeSlope() {
    if (this.slope && this.slopeLoaded === this.loaded) return;
    this.slopeLoaded = this.loaded;
    const st = this.states!;
    const out = new Float32Array(this.n);
    const CELL = 0.5;
    const groups = new Map<string, number[]>();
    for (let i = 1; i < this.loaded; ++i) {
      if ((this.type[i] & 0x7f) !== MoveType.Extrude) continue;
      const s = this.state[i];
      if (st.shell[s] === 0xff) continue;
      const key = `${st.label[s]}|${st.patch[s]}|${st.shell[s]}`;
      let g = groups.get(key);
      if (!g) groups.set(key, (g = []));
      g.push(i);
    }
    for (const ids of groups.values()) {
      const grid = new Map<number, [number, number]>();
      const cell = (x: number, y: number) => Math.round(x / CELL) * 100003 + Math.round(y / CELL);
      for (const i of ids) {
        const k = cell(this.pos[i * 3], this.pos[i * 3 + 1]);
        const c = grid.get(k);
        if (c) { c[0] += this.pos[i * 3 + 2]; c[1]++; } else grid.set(k, [this.pos[i * 3 + 2], 1]);
      }
      const z = (cx: number, cy: number) => {
        const c = grid.get(cx * 100003 + cy);
        return c ? c[0] / c[1] : NaN;
      };
      for (const i of ids) {
        const cx = Math.round(this.pos[i * 3] / CELL), cy = Math.round(this.pos[i * 3 + 1] / CELL);
        let gx = NaN, gy = NaN;
        for (let r = 1; r <= 3 && (Number.isNaN(gx) || Number.isNaN(gy)); ++r) {
          if (Number.isNaN(gx)) {
            const a = z(cx + r, cy), b = z(cx - r, cy), c0 = z(cx, cy);
            gx = !Number.isNaN(a) && !Number.isNaN(b) ? (a - b) / (2 * r * CELL) : !Number.isNaN(a) ? (a - c0) / (r * CELL) : !Number.isNaN(b) ? (c0 - b) / (r * CELL) : NaN;
          }
          if (Number.isNaN(gy)) {
            const a = z(cx, cy + r), b = z(cx, cy - r), c0 = z(cx, cy);
            gy = !Number.isNaN(a) && !Number.isNaN(b) ? (a - b) / (2 * r * CELL) : !Number.isNaN(a) ? (a - c0) / (r * CELL) : !Number.isNaN(b) ? (c0 - b) / (r * CELL) : NaN;
          }
        }
        const g = Math.hypot(Number.isNaN(gx) ? 0 : gx, Number.isNaN(gy) ? 0 : gy);
        out[i] = (Math.atan(g) * 180) / Math.PI;
      }
    }
    this.slope = out;
  }
}

export interface LoadHandlers {
  header(d: PreviewData): void;
  chunk(d: PreviewData, start: number, count: number): void;
  done(d: PreviewData): void;
  error(d: PreviewData, message: string): void;
}

export function supportGrams(d: PreviewData | null, total: number | null): number | null {
  if (!d?.done) return null;
  const mm = d.roleFilament[14] + d.roleFilament[15] + d.roleFilament[16];
  const all = d.filamentMm.reduce((a, b) => a + (b ?? 0), 0);
  return mm <= 0 ? 0 : total != null && all > 0 ? (total * mm) / all : null;
}

const spawnLoader = () => new Worker(new URL('./loader.worker.ts', import.meta.url), { type: 'module' });
const spawnSegWorker = () => new Worker(new URL('./segment.worker.ts', import.meta.url), { type: 'module' });
let spare: Worker | null = null;
export function prewarmMovesLoader() {
  try { spare ??= spawnLoader(); } catch {}
}

export function loadMoves(src: WorkerIn, on: LoadHandlers, colours?: string[]): { data: PreviewData; cancel(): void } {
  const d = new PreviewData();
  if (colours?.length) d.meta = { ...d.meta, extruder_colors: colours };
  d.sourceUrl = src.url?.split('?')[0];
  let worker: Worker;
  try {
    worker = spare ?? spawnLoader();
    spare = null;
  } catch (err) {
    d.error = String(err instanceof Error ? err.message : err);
    queueMicrotask(() => on.error(d, d.error!));
    return { data: d, cancel() {} };
  }
  const tStart = performance.now();
  let active = true;
  const pool: { w: Worker; busy: boolean }[] = [];
  const segQueue: { segIndex: number; segStart: number; segMoves: number; segBlocks: number; body: Uint8Array }[] = [];
  const freeSegBuffers: ArrayBuffer[] = [];
  const decodedPending = new Map<number, Extract<SegWorkerOut, { kind: 'decoded' }>>();
  let nextSegToCommit = 0;
  let streamDone: { layers: LayerRec[]; meta: StreamMeta; bytes: number; totalSegments?: number } | null = null;
  let poolHeader: { header: Header; stateTable: Uint32Array; shellLayers: boolean } | null = null;

  const stopPool = () => {
    for (const p of pool) p.w.terminate();
    pool.length = 0;
    segQueue.length = 0;
    freeSegBuffers.length = 0;
    decodedPending.clear();
  };
  const wake = (e: Event) => { if (e.type === 'online' || !document.hidden) worker.postMessage({ kind: 'wake' }); };
  const cancel = () => {
    active = false;
    window.removeEventListener('online', wake);
    document.removeEventListener('visibilitychange', wake);
    worker.terminate();
    stopPool();
  };
  window.addEventListener('online', wake);
  document.addEventListener('visibilitychange', wake);
  const fail = (message: string) => {
    if (!active) return;
    d.error = message;
    cancel();
    on.error(d, message);
  };

  const finishIfReady = () => {
    if (!active || !streamDone) return;
    if (streamDone.totalSegments != null && nextSegToCommit < streamDone.totalSegments) return;
    const fin = streamDone;
    streamDone = null;
    d.meta = colours?.length && !fin.meta.extruder_colors?.length ? { ...fin.meta, extruder_colors: colours } : fin.meta;
    d.finalizeLayers(fin.layers);
    d.loadMs = performance.now() - tStart;
    d.bytes = fin.bytes;
    d.done = true;
    on.done(d);
    cancel();
  };

  let commitScheduled = false;
  const scheduleCommit = () => {
    if (commitScheduled || !active) return;
    commitScheduled = true;
    setTimeout(() => {
      commitScheduled = false;
      commitPending();
    }, 0);
  };

  const commitPending = () => {
    if (!active) return;
    const t0 = performance.now();
    while (active && decodedPending.has(nextSegToCommit)) {
      const m = decodedPending.get(nextSegToCommit)!;
      decodedPending.delete(nextSegToCommit);
      ++nextSegToCommit;
      d.onChunk(m.chunk, m.stats, m.lod1, m.lod1Blocks, m.lod2, m.lod2Blocks, m.blockBoxes);
      if (freeSegBuffers.length < pool.length) freeSegBuffers.push(m.chunk.buffer);
      on.chunk(d, m.chunk.start, m.chunk.count);
      worker.postMessage({ kind: 'ready' });
      if (segQueue.length) pumpPool();
      if (decodedPending.has(nextSegToCommit) && performance.now() - t0 >= 12) {
        scheduleCommit();
        return;
      }
    }
    finishIfReady();
  };

  const startPool = () => {
    if (pool.length || !poolHeader) return;
    const maxWorkers = Math.min(Math.max(2, (navigator.hardwareConcurrency || 4) - 2), 6);
    const count = Math.min(maxWorkers, Math.max(2, Math.ceil(poolHeader.header.moveCount / 1048576)));
    for (let i = 0; i < count; ++i) {
      const w = spawnSegWorker();
      const slot = { w, busy: false };
      w.onerror = (e) => { e.preventDefault(); fail(e.message || 'Oops! The 3D preview worker stopped'); };
      w.onmessage = (ev: MessageEvent<SegWorkerOut>) => {
        if (!active) return;
        const res = ev.data;
        if (res.kind === 'error') return fail(res.message);
        slot.busy = false;
        decodedPending.set(res.segIndex, res);
        pumpPool();
        commitPending();
      };
      w.postMessage({ kind: 'init', ...poolHeader } satisfies SegWorkerIn);
      pool.push(slot);
    }
  };

  const pumpPool = () => {
    if (!active) return;
    for (const slot of pool) {
      if (!slot.busy && segQueue.length) {
        const job = segQueue.shift()!;
        const buffer = freeSegBuffers.pop();
        slot.busy = true;
        const transfers: Transferable[] = buffer ? [job.body.buffer, buffer] : [job.body.buffer];
        slot.w.postMessage({ kind: 'decode', ...job, buffer } satisfies SegWorkerIn, transfers);
      }
    }
  };

  worker.onerror = (e) => { e.preventDefault(); fail(e.message || 'Oops! The 3D preview worker stopped'); };
  worker.onmessageerror = () => fail('Oops! Couldn\'t load the preview data into the 3D viewer');
  worker.onmessage = (e: MessageEvent<WorkerOut>) => {
    if (!active) return;
    try {
      const m = e.data;
      if (m.kind === 'header') {
        stopPool();
        nextSegToCommit = 0;
        streamDone = null;
        poolHeader = m.stateTable ? { header: m.header, stateTable: m.stateTable, shellLayers: m.shellLayers } : null;
        d.onHeader(m.header, m.states, m.bytesTotal, m.shellLayers);
        on.header(d);
      } else if (m.kind === 'lead') {
        startPool();
        for (const slot of pool) slot.w.postMessage(m satisfies SegWorkerIn);
      } else if (m.kind === 'segment') {
        d.bytes = m.bytes;
        segQueue.push({ segIndex: m.segIndex, segStart: m.segStart, segMoves: m.segMoves, segBlocks: m.segBlocks, body: m.body });
        pumpPool();
      } else if (m.kind === 'chunk') {
        if (m.states) putStates(d.states!, m.states, m.statesAt);
        d.bytes = m.bytes;
        if (m.segIndex != null) ++nextSegToCommit;
        d.onChunk(m.chunk, m.stats, m.lod1, m.lod1Blocks, m.lod2, m.lod2Blocks, m.blockBoxes);
        on.chunk(d, m.chunk.start, m.chunk.count);
        worker.postMessage({ kind: 'ready', buffer: m.chunk.buffer }, [m.chunk.buffer]);
        commitPending();
      } else if (m.kind === 'done') {
        streamDone = { layers: m.layers, meta: m.meta, bytes: m.bytes, totalSegments: m.totalSegments };
        finishIfReady();
      } else {
        fail(m.message);
      }
    } catch (err) { fail(String(err instanceof Error ? err.message : err)); }
  };
  try { worker.postMessage(src); } catch (err) {
    queueMicrotask(() => fail(String(err instanceof Error ? err.message : err)));
  }
  return { data: d, cancel };
}
