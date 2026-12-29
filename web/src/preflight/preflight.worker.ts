import { analyze, type Analysis, type AnalyzeIn } from './analyze';

export type PreflightIn = AnalyzeIn & { id: number };
export type PreflightOut = Analysis & { id: number };

self.onmessage = (e: MessageEvent<PreflightIn>) => {
  const { id, ...inp } = e.data, out: PreflightOut = { id, ...analyze(inp) };
  (self as unknown as Worker).postMessage(out, [...out.floating, ...out.overhangs].map((r) => r.tris.buffer));
};
