import { PackedMovesV2 } from './packed_v2';
import { allocChunk, buildChunkGeometry, summarizeChunk } from './lod';
import type { ChunkStats, Header, MoveChunk } from './format';

export type SegWorkerIn =
  | { kind: 'init'; header: Header; stateTable: Uint32Array; shellLayers: boolean }
  | { kind: 'lead'; segStart: number; segMoves: number; segBlocks: number; body: Uint8Array }
  | { kind: 'decode'; segIndex: number; segStart: number; segMoves: number; segBlocks: number; body: Uint8Array; buffer?: ArrayBuffer };

export type SegWorkerOut =
  | {
      kind: 'decoded';
      segIndex: number;
      chunk: MoveChunk;
      stats: ChunkStats;
      lod1: Uint32Array;
      lod1Blocks: Uint32Array;
      lod2: Uint32Array;
      lod2Blocks: Uint32Array;
      blockBoxes: Float32Array;
    }
  | { kind: 'error'; message: string };

let header: Header | null = null;
let packed: PackedMovesV2 | null = null;
let shellLayers = false;

self.onmessage = (e: MessageEvent<SegWorkerIn>) => {
  try {
    const m = e.data;
    if (m.kind === 'init') {
      header = m.header;
      shellLayers = m.shellLayers;
      packed = new PackedMovesV2(header, m.stateTable);
      return;
    }
    const h = header!, pm = packed!;
    const body = m.body;
    if (m.kind === 'lead') {
      pm.segment(body, m.segBlocks, allocChunk(m.segStart, m.segMoves, h.extended, !!h.oriented, h.stateCount), h.extended);
      return;
    }
    const dv = new DataView(body.buffer, body.byteOffset, body.byteLength);
    const prev: [number, number, number] = [
      dv.getInt32(32, true) / 1000,
      dv.getInt32(36, true) / 1000,
      dv.getInt32(40, true) / 1000,
    ];
    const c = allocChunk(m.segStart, m.segMoves, h.extended, !!h.oriented, h.stateCount, m.buffer);
    pm.segment(body, m.segBlocks, c, h.extended);
    const stats = summarizeChunk(c, pm.states, shellLayers);
    const { lod1, lod1Blocks, lod2, lod2Blocks, blockBoxes } = buildChunkGeometry(c, prev);
    c.de = new Float32Array(0);
    c.layer = new Uint32Array(0);
    const transfers: Transferable[] = [
      c.buffer,
      lod1.buffer, lod1Blocks.buffer, lod2.buffer, lod2Blocks.buffer, blockBoxes.buffer,
      stats.optionIds.buffer, stats.retractIds.buffer, stats.retractDe.buffer, stats.roleTime.buffer, stats.roleFilament.buffer,
    ];
    (self as unknown as Worker).postMessage(
      { kind: 'decoded', segIndex: m.segIndex, chunk: c, stats, lod1, lod1Blocks, lod2, lod2Blocks, blockBoxes } satisfies SegWorkerOut,
      transfers,
    );
  } catch (err) {
    (self as unknown as Worker).postMessage({ kind: 'error', message: String(err instanceof Error ? err.message : err) } satisfies SegWorkerOut);
  }
};
