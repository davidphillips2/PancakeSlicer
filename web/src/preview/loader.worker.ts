import { unzipSync } from 'fflate';
import { gcodeToStream } from './gcode';
import { PackedMovesV1 } from './packed_v1';
import { PackedMovesV2, isFresh, isLead } from './packed_v2';
import { allocChunk, buildChunkGeometry, summarizeChunk } from './lod';
import { openWire, wakeWire, type Wire } from './wire';
import { CHUNK, MAGIC, PACKED2_MAGIC, PACKED_MAGIC, TRANSFER_FORM, TRANSFER_MAGIC, readHeader, sliceStates, transferBlockSize, readStates, readStatistics, type ChunkStats, type Header, type LayerRec, type MoveChunk, type States, type StreamMeta } from './format';

export type WorkerIn = { url?: string; file?: Blob; shellLayers?: boolean };
export type WorkerOut =
  | { kind: 'header'; header: Header; states: States; stateTable?: Uint32Array; bytesTotal: number; shellLayers: boolean }
  | {
      kind: 'chunk';
      segIndex?: number;
      chunk: MoveChunk;
      stats: ChunkStats;
      lod1: Uint32Array;
      lod1Blocks: Uint32Array;
      lod2: Uint32Array;
      lod2Blocks: Uint32Array;
      blockBoxes: Float32Array;
      states: States | null;
      statesAt: number;
      bytes: number;
    }
  | { kind: 'lead'; segStart: number; segMoves: number; segBlocks: number; body: Uint8Array }
  | { kind: 'segment'; segIndex: number; segStart: number; segMoves: number; segBlocks: number; body: Uint8Array; bytes: number }
  | { kind: 'done'; layers: LayerRec[]; meta: StreamMeta; ms: number; bytes: number; totalSegments?: number }
  | { kind: 'error'; message: string };

const post = (m: WorkerOut, transfer: Transferable[] = []) => (self as unknown as Worker).postMessage(m, transfer);

async function open(src: WorkerIn, wire: Wire): Promise<{ stream: ReadableStream<Uint8Array>; total: number; wide: boolean }> {
  let body: ReadableStream<Uint8Array>;
  let total = 0, wide = true;
  if (src.file) {
    const peek = new Uint8Array(await src.file.slice(0, 8).arrayBuffer());
    const magic = String.fromCharCode(...peek);
    if (magic.startsWith('PK') || (magic !== MAGIC && magic !== TRANSFER_MAGIC && magic !== PACKED_MAGIC && magic !== PACKED2_MAGIC && !(peek[0] === 0x1f && peek[1] === 0x8b))) {
      let text: string;
      if (magic.startsWith('PK')) {
        const zip = unzipSync(new Uint8Array(await src.file.arrayBuffer()), { filter: (f) => /^Metadata\/plate_\d+\.gcode$/.test(f.name) });
        const name = Object.keys(zip).sort()[0];
        if (!name) throw new Error('no plate G-code in this 3MF');
        text = new TextDecoder().decode(zip[name]);
      } else text = await src.file.text();
      const stream = new Blob([gcodeToStream(text)]);
      return { stream: stream.stream() as ReadableStream<Uint8Array>, total: stream.size, wide };
    }
    body = src.file.stream() as ReadableStream<Uint8Array>;
    total = src.file.size;
  } else {
    const url = new URL(src.url!, self.location.href);
    if (url.pathname.endsWith('/moves')) {
      wide = url.searchParams.get('extended') === '1';
      url.searchParams.set('extended', '1');
      if (typeof DecompressionStream !== 'undefined') url.searchParams.set('raw', '1');
    }
    const nearby = ['localhost', '127.0.0.1', '[::1]'].includes(url.hostname);
    if (!url.searchParams.has('form')) url.searchParams.set('form', nearby ? 'plain' : TRANSFER_FORM);
    ({ body, total } = await openWire(url, wire));
  }
  const reader = body.getReader();
  const first = await reader.read();
  let head = first.value ?? new Uint8Array(), ended = first.done;
  while (!ended && head.length < 2) {
    const next = await reader.read();
    ended = next.done;
    if (next.value) {
      const joined = new Uint8Array(head.length + next.value.length);
      joined.set(head);
      joined.set(next.value, head.length);
      head = joined;
    }
  }
  const rest = new ReadableStream<Uint8Array>({
    start(c) {
      if (head.length) c.enqueue(head);
      if (ended) c.close();
    },
    async pull(c) {
      const { value, done } = await reader.read();
      if (done) c.close();
      else c.enqueue(value);
    },
    cancel(reason) { return reader.cancel(reason); },
  });
  if (head[0] === 0x1f && head[1] === 0x8b) {
    if (typeof DecompressionStream === 'undefined')
      throw new Error('Unsupported browser: gzip preview requires Chrome or Edge 109+, Firefox 115+, or Safari 16.4+.');
    return { stream: rest.pipeThrough(new DecompressionStream('gzip') as unknown as TransformStream<Uint8Array, Uint8Array>), total: 0, wide };
  }
  return { stream: rest, total, wide };
}

class Bytes {
  buf = new Uint8Array(1 << 20);
  len = 0;
  pos = 0;
  push(b: Uint8Array) {
    if (this.len + b.length > this.buf.length) {
      const keep = this.len - this.pos;
      const cap = Math.max(this.buf.length, (keep + b.length) * 2);
      if (cap > this.buf.length) {
        const next = new Uint8Array(cap);
        next.set(this.buf.subarray(this.pos, this.len), 0);
        this.buf = next;
      } else this.buf.copyWithin(0, this.pos, this.len);
      this.len = keep;
      this.pos = 0;
    }
    this.buf.set(b, this.len);
    this.len += b.length;
  }
  get avail() {
    return this.len - this.pos;
  }
  view(n: number) {
    return new DataView(this.buf.buffer, this.buf.byteOffset + this.pos, n);
  }
}

function untransfer(q: Bytes, first: number, n: number, m: number, t: number, words: number, diffs: Uint32Array, winMask: number, prev: Uint32Array, out: Uint32Array): DataView {
  const b = q.buf, at = q.pos + 8;
  const tokens = new DataView(b.buffer, b.byteOffset + at, 12 * t);
  const lit = at + 12 * t;
  let o = first, li = 0;
  const literal = (count: number) => {
    if (li + count > m) throw new Error('invalid transfer block (literals)');
    for (const end = li + count; li < end; ++li, ++o) {
      const base = (o & winMask) * words;
      for (let w = 0, p = lit + li; w < words; ++w, p += 4 * m)
        diffs[base + w] = (b[p] | b[p + m] << 8 | b[p + 2 * m] << 16 | b[p + 3 * m] << 24) >>> 0;
    }
  };
  for (let k = 0; k < t; ++k) {
    literal(tokens.getUint32(k * 4, true));
    const dist = tokens.getUint32((t + k) * 4, true), len = tokens.getUint32((2 * t + k) * 4, true);
    if (!dist || dist > o || o + len > first + n) throw new Error('invalid transfer block (copy)');
    for (let r = 0; r < len; ++r) {
      const dst = ((o + r) & winMask) * words, src = ((o + r - dist) & winMask) * words;
      for (let w = 0; w < words; ++w) diffs[dst + w] = diffs[src + w];
    }
    o += len;
  }
  literal(m - li);
  if (o !== first + n) throw new Error('invalid transfer block (moves)');
  for (let i = 0; i < n; ++i) {
    const base = ((first + i) & winMask) * words, ob = i * words;
    for (let w = 0; w < words; ++w) out[ob + w] = prev[w] = (prev[w] + diffs[base + w]) >>> 0;
  }
  return new DataView(out.buffer, 0, n * words * 4);
}

function readMeta(bytes: Uint8Array): StreamMeta {
  try {
    const value = JSON.parse(new TextDecoder().decode(bytes));
    if (!value || typeof value !== 'object' || Array.isArray(value)) return {};
    return { ...value, statistics: readStatistics(value.statistics) };
  } catch {
    return {};
  }
}

function postChunk(c: MoveChunk, stats: ChunkStats, lod1: Uint32Array, lod1Blocks: Uint32Array, lod2: Uint32Array, lod2Blocks: Uint32Array, blockBoxes: Float32Array, states: States | null, statesAt: number, bytes: number, segIndex?: number) {
  c.de = new Float32Array(0);
  c.layer = new Uint32Array(0);
  const transfers: Transferable[] = [
    c.buffer,
    lod1.buffer, lod1Blocks.buffer, lod2.buffer, lod2Blocks.buffer, blockBoxes.buffer,
    stats.optionIds.buffer, stats.retractIds.buffer, stats.retractDe.buffer, stats.roleTime.buffer, stats.roleFilament.buffer,
  ];
  post({ kind: 'chunk', segIndex, chunk: c, stats, lod1, lod1Blocks, lod2, lod2Blocks, blockBoxes, states, statesAt, bytes }, transfers);
}

async function run(src: WorkerIn, wire: Wire) {
  const t0 = performance.now();
  const { stream, total, wide } = await open(src, wire);
  const reader = stream.getReader();
  const q = new Bytes();
  let received = 0;
  let header: Header | null = null;
  let states: States | null = null;
  let parsed = 0;
  let stage: 'header' | 'states' | 'moves' | 'layers' | 'meta' | 'end' = 'header';
  const fileLayers: LayerRec[] = [];
  let meta: StreamMeta = {};
  let prev: [number, number, number] = [0, 0, 0];
  let eof = false;
  let diffs = new Uint32Array(0), winMask = 0, last = new Uint32Array(0), records = new Uint32Array(0);
  let block = 0;
  let packed: PackedMovesV1 | PackedMovesV2 | null = null;
  let segCount = 0;
  const shellLayers = !!src.shellLayers;

  const room = async (most: number) => {
    if (inFlight >= most) await new Promise<void>((resolve) => { resume = resolve; });
    ++inFlight;
  };

  const flushSegments = async (final: boolean) => {
    const h = header!, pm = packed as PackedMovesV2;
    while (parsed < h.moveCount) {
      const size = q.avail >= 16 ? 16 + q.view(16).getUint32(12, true) : Infinity;
      if (q.avail < size) {
        if (final) throw new Error('truncated move stream (moves)');
        return;
      }
      const dv = q.view(16), segStart = dv.getUint32(0, true), segMoves = dv.getUint32(4, true), segBlocks = dv.getUint32(8, true);
      if (segStart !== parsed || !segMoves || parsed + segMoves > h.moveCount) throw new Error('invalid toolpath segment');
      const body = q.buf.subarray(q.pos + 16, q.pos + size), segIndex = segCount++;
      if (isFresh(segBlocks)) {
        await room(10);
        const copy = body.slice();
        post({ kind: 'segment', segIndex, segStart, segMoves, segBlocks, body: copy, bytes: received }, [copy.buffer]);
      } else {
        if (isLead(segBlocks)) post({ kind: 'lead', segStart, segMoves, segBlocks, body: body.slice() });
        const c = allocChunk(segStart, segMoves, h.extended, !!h.oriented, h.stateCount, freeBuffers.pop());
        pm.segment(body, segBlocks, c, h.extended);
        const stats = summarizeChunk(c, states!, shellLayers);
        const { lod1, lod1Blocks, lod2, lod2Blocks, blockBoxes } = buildChunkGeometry(c, prev);
        prev = [c.pos[(segMoves - 1) * 3], c.pos[(segMoves - 1) * 3 + 1], c.pos[(segMoves - 1) * 3 + 2]];
        postChunk(c, stats, lod1, lod1Blocks, lod2, lod2Blocks, blockBoxes, null, 0, received, segIndex);
        await room(4);
      }
      q.pos += size;
      parsed += segMoves;
    }
  };

  const flushMoves = async (final: boolean) => {
    const h = header!;
    if (h.transfer === 3) return flushSegments(final);
    const maxBatch = h.transfer === 2 ? 16 : 8;
    while (parsed < h.moveCount) {
      const frame = h.transfer === 2;
      const copied = h.transfer === 1;
      const targetBlocks = block < 5 ? 1 : maxBatch;
      let batchMoves = 0;
      const frameMeta: { n: number; rows: number; pos: number; size: number; literals: number; copies: number }[] = [];
      let scanPos = q.pos;
      for (let b = 0; b < targetBlocks && parsed + batchMoves < h.moveCount; ++b) {
        const avail = q.len - scanPos;
        if (frame && avail < 12) {
          if (final && b === 0) throw new Error('truncated move stream (moves)');
          break;
        }
        const dvScan = avail >= 12 ? new DataView(q.buf.buffer, q.buf.byteOffset + scanPos, Math.min(avail, 12)) : avail >= 8 ? new DataView(q.buf.buffer, q.buf.byteOffset + scanPos, 8) : null;
        const n = frame ? dvScan!.getUint32(0, true) : Math.min(copied ? transferBlockSize(block + b) : CHUNK, h.moveCount - parsed - batchMoves);
        if (!n || n > CHUNK || n > h.moveCount - parsed - batchMoves) throw new Error('invalid toolpath block');
        const literals = copied && dvScan ? dvScan.getUint32(0, true) : 0;
        const copies = copied && dvScan ? dvScan.getUint32(4, true) : 0;
        const rows = frame ? dvScan!.getUint32(4, true) : 0;
        const size = frame ? 12 + dvScan!.getUint32(8, true) : !copied ? n * h.moveStride : dvScan ? 8 + 12 * copies + literals * h.moveStride : Infinity;
        if (avail < size) {
          if (final && b === 0) throw new Error('truncated move stream (moves)');
          break;
        }
        frameMeta.push({ n, rows, pos: scanPos, size, literals, copies });
        batchMoves += n;
        scanPos += size;
      }
      if (!frameMeta.length) return;
      const c = allocChunk(parsed, batchMoves, h.extended, !!h.oriented, h.stateCount, freeBuffers.pop());
      const known = packed?.stateCount ?? 0;
      let off = 0;
      for (const fm of frameMeta) {
        if (packed) {
          packed.block(q.buf.subarray(fm.pos + 12, fm.pos + fm.size), fm.rows, c, h.extended, off, fm.n);
        } else {
          const words = h.moveStride / 4;
          q.pos = fm.pos;
          const dv = copied ? untransfer(q, parsed + off, fm.n, fm.literals, fm.copies, words, diffs, winMask, last, records) : q.view(fm.size);
          for (let i = 0, o = 0; i < fm.n; ++i, o += h.moveStride) {
            const idx = off + i;
            c.gcode[idx] = dv.getUint32(o, true);
            c.type[idx] = dv.getUint8(o + 4);
            c.role[idx] = dv.getUint8(o + 5);
            c.extruder[idx] = dv.getUint8(o + 6);
            c.cp[idx] = dv.getUint8(o + 7);
            const o3 = idx * 3;
            c.pos[o3] = dv.getFloat32(o + 8, true);
            c.pos[o3 + 1] = dv.getFloat32(o + 12, true);
            c.pos[o3 + 2] = dv.getFloat32(o + 16, true);
            c.de[idx] = dv.getFloat32(o + 20, true);
            c.feed[idx] = dv.getFloat32(o + 24, true);
            c.width[idx] = dv.getFloat32(o + 28, true);
            c.height[idx] = dv.getFloat32(o + 32, true);
            c.mm3[idx] = dv.getFloat32(o + 36, true);
            c.time[idx] = dv.getFloat32(o + 40, true);
            if (h.extended) {
              c.actual[idx] = dv.getFloat32(o + 52, true);
              c.clearance[idx] = dv.getFloat32(o + 56, true);
            }
            if (h.oriented) {
              const at = o + h.moveStride - 16;
              for (let k = 0; k < 3; ++k) c.orientation[idx * 3 + k] = dv.getFloat32(at + k * 4, true);
            }
            c.layer[idx] = dv.getUint32(o + 44, true);
            let st = dv.getUint32(o + 48, true);
            if (st >= h.stateCount) st = 0;
            c.state[idx] = st;
          }
        }
        off += fm.n;
        ++block;
      }
      q.pos = scanPos;
      const stats = summarizeChunk(c, states!, shellLayers);
      const { lod1, lod1Blocks, lod2, lod2Blocks, blockBoxes } = buildChunkGeometry(c, prev);
      prev = [c.pos[(batchMoves - 1) * 3], c.pos[(batchMoves - 1) * 3 + 1], c.pos[(batchMoves - 1) * 3 + 2]];
      parsed += batchMoves;
      postChunk(
        c, stats, lod1, lod1Blocks, lod2, lod2Blocks, blockBoxes,
        packed && packed.stateCount > known ? sliceStates(packed.states, known, packed.stateCount) : null,
        known, received,
      );
      await room(4);
    }
  };

  for (;;) {
    if (!eof) {
      const { value, done } = await reader.read();
      if (done) eof = true;
      else {
        q.push(value);
        received += value.length;
      }
    }
    if (stage === 'header' && q.avail >= 64) {
      const dv0 = q.view(64);
      const h = readHeader(dv0);
      if (q.avail < h.headerSize) { if (eof) throw new Error('truncated header'); continue; }
      if (!wide) h.extended = false;
      header = h;
      q.pos += h.headerSize;
      stage = 'states';
    }
    if (stage === 'states' && header?.transfer === 2) {
      packed = new PackedMovesV1(header);
      states = packed.states;
      post({ kind: 'header', header, states, bytesTotal: total, shellLayers });
      stage = 'moves';
    }
    if (stage === 'states' && header?.transfer === 3 && q.avail >= 12) {
      const dv = q.view(12), size = 12 + dv.getUint32(8, true);
      if (q.avail >= size) {
        const pm = packed = new PackedMovesV2(header);
        pm.readStates(q.buf.subarray(q.pos + 12, q.pos + size), dv.getUint32(0, true));
        states = pm.states;
        q.pos += size;
        post({ kind: 'header', header, states, stateTable: pm.stateTable, bytesTotal: total, shellLayers });
        stage = 'moves';
      }
    }
    if (stage === 'states' && header && header.transfer < 2 && q.avail >= header.stateCount * header.stateStride) {
      states = readStates(q.view(header.stateCount * header.stateStride), 0, header);
      q.pos += header.stateCount * header.stateStride;
      if (header.transfer === 1) {
        const words = header.moveStride / 4;
        const winSize = header.moveCount <= (1 << 18) ? 1 << Math.ceil(Math.log2(Math.max(header.moveCount, 2))) : 1 << 18;
        winMask = winSize - 1;
        diffs = new Uint32Array(winSize * words);
        last = new Uint32Array(words);
        records = new Uint32Array(CHUNK * words);
      }
      post({ kind: 'header', header, states, bytesTotal: total, shellLayers });
      stage = 'moves';
    }
    if (stage === 'moves') {
      await flushMoves(eof);
      if (parsed === header!.moveCount) stage = 'layers';
    }
    if (stage === 'layers' && packed) {
      const size = q.avail >= 12 ? 12 + q.view(12).getUint32(8, true) : Infinity;
      if (q.avail >= size) {
        const end = packed.tail(q.buf.subarray(q.pos + 12, q.pos + size), header!.layerCount, header!.metaBytes);
        fileLayers.push(...end.layers);
        meta = readMeta(end.meta);
        stage = 'end';
      }
    } else if (stage === 'layers' && q.avail >= header!.layerCount * header!.layerStride) {
      const h = header!;
      const dv = q.view(h.layerCount * h.layerStride);
      for (let i = 0, o = 0; i < h.layerCount; ++i, o += h.layerStride)
        fileLayers.push({ id: dv.getUint32(o, true), first: Number(dv.getBigUint64(o + 4, true)), z: dv.getFloat32(o + 12, true) });
      q.pos += h.layerCount * h.layerStride;
      stage = 'meta';
    }
    if (stage === 'meta' && q.avail >= header!.metaBytes) {
      const bytes = q.buf.slice(q.pos, q.pos + header!.metaBytes);
      meta = readMeta(bytes);
      stage = 'end';
    }
    if (stage === 'end') break;
    if (eof) throw new Error(`truncated move stream (${stage})`);
  }
  post({ kind: 'done', layers: fileLayers, meta, ms: performance.now() - t0, bytes: received, totalSegments: header!.transfer === 3 ? segCount : undefined });
}

async function load(src: WorkerIn) {
  for (let left = 3; ; --left) {
    const wire: Wire = { changed: false };
    try { return await run(src, wire); } catch (err) { if (!wire.changed || !left) throw err; }
  }
}

let inFlight = 0;
let resume: (() => void) | null = null;
const freeBuffers: ArrayBuffer[] = [];
self.onmessage = (e: MessageEvent<WorkerIn | { kind: 'ready'; buffer?: ArrayBuffer } | { kind: 'wake' }>) => {
  if ('kind' in e.data) {
    if (e.data.kind === 'wake') return wakeWire();
    if (e.data.buffer && freeBuffers.length < 4) freeBuffers.push(e.data.buffer);
    if (inFlight > 0) --inFlight;
    if (inFlight < 10 && resume) {
      const next = resume;
      resume = null;
      next();
    }
    return;
  }
  inFlight = 0;
  freeBuffers.length = 0;
  load(e.data).catch((err) => post({ kind: 'error', message: String(err?.message ?? err) }));
};
