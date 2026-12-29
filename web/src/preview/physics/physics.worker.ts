import { simulate, type SimEnv, type SimInput, type SimResult } from './sim';
import { analyze, metric, metricText, type Finding } from './advice';

export type PhysicsIn =
  | { kind: 'load'; input: SimInput; layerZ: Float32Array }
  | { kind: 'run'; id: number; env: SimEnv };

export interface FixOutcome { finding: string; fix: string; before: string; after: string; better: boolean; result: SimResult }

export type PhysicsOut =
  | { kind: 'result'; id: number; result: SimResult; findings: Finding[] }
  | { kind: 'fix'; id: number; outcome: FixOutcome }
  | { kind: 'done'; id: number }
  | { kind: 'error'; id: number; message: string };

let input: SimInput | null = null;
let layerZ: Float32Array = new Float32Array(0);
let latest = 0;
const queue: PhysicsIn[] = [];
let busy = false;

const arrays = (r: SimResult) => {
  const tl = r.timeline;
  const extra = tl ? [tl.frameT, tl.frameOff, tl.frameData, tl.tCum, tl.vox, tl.tExit, tl.tEq, tl.tau, tl.ckT, tl.ckW, tl.ckC, tl.colM] : [];
  return [r.thermal, r.warp, r.sag, r.sheen, r.string, r.curl, r.weld, r.crack, r.flow, r.lean, r.disp, r.exposed, ...extra].map((a) => a.buffer) as ArrayBuffer[];
};

async function run(id: number, env: SimEnv) {
  if (!input) return;
  const base = simulate(input, env);
  const zOf = (l: number) => layerZ[Math.min(layerZ.length - 1, Math.max(0, l))] ?? 0;
  const findings = analyze(input, env, base, zOf);
  const metrics = new Map(findings.map((f) => [f.id, { m: metric(f.channel, base), t: metricText(f.channel, base) }]));
  postMessage({ kind: 'result', id, result: base, findings } satisfies PhysicsOut, { transfer: arrays(base) });
  for (const f of findings) for (const fix of f.fixes) {
    await new Promise((r) => setTimeout(r, 0));
    if (id !== latest) return;
    const r = simulate(input, { ...env, ...fix.env }, fix.mods ?? {});
    r.timeline = null;
    const before = metrics.get(f.id)!;
    const outcome: FixOutcome = { finding: f.id, fix: fix.id, before: before.t, after: metricText(f.channel, r), better: metric(f.channel, r) < before.m * 0.9, result: r };
    postMessage({ kind: 'fix', id, outcome } satisfies PhysicsOut, { transfer: arrays(r) });
  }
  postMessage({ kind: 'done', id } satisfies PhysicsOut);
}

async function pump() {
  if (busy) return;
  busy = true;
  while (queue.length) {
    const m = queue.shift()!;
    if (m.kind === 'load') { input = m.input; layerZ = m.layerZ; continue; }
    if (m.id !== latest) continue;
    try { await run(m.id, m.env); } catch (e) { postMessage({ kind: 'error', id: m.id, message: String(e instanceof Error ? e.message : e) } satisfies PhysicsOut); }
  }
  busy = false;
}

self.onmessage = (e: MessageEvent<PhysicsIn>) => {
  if (e.data.kind === 'run') latest = e.data.id;
  queue.push(e.data);
  void pump();
};
