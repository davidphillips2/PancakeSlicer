import { sha256 } from './sha256';

const SMALL = 1 << 20;
const waiting = new Map<number, (digest?: string) => void>();
let worker: Worker | null | undefined, serial = 0;

function start(): Worker | null {
  if (worker !== undefined) return worker;
  const stop = () => { worker?.terminate(); worker = null; for (const done of waiting.values()) done(); waiting.clear(); };
  try {
    worker = new Worker(new URL('./hash.worker.ts', import.meta.url), { type: 'module' });
    worker.onmessage = ({ data }: MessageEvent<{ id: number; digest?: string }>) => { waiting.get(data.id)?.(data.digest); waiting.delete(data.id); };
    worker.onerror = (event) => { event.preventDefault(); stop(); };
    worker.onmessageerror = stop;
  } catch { worker = null; }
  return worker;
}

export async function hashBlob(blob: Blob): Promise<string> {
  const active = blob.size > SMALL ? start() : null;
  const digest = active && await new Promise<string | undefined>((resolve) => {
    const id = ++serial;
    waiting.set(id, resolve);
    active.postMessage({ id, blob });
  });
  return digest || sha256(blob);
}
