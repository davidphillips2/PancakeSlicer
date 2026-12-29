export const OUTAGE_MS = 120_000;

export function backoffDelay(attempt: number, base = 500, cap = 5000): number {
  const top = Math.min(cap, base * 2 ** Math.min(attempt, 10));
  return Math.round(top / 2 + Math.random() * top / 2);
}

export function whenReachable(ms: number, run: () => void): () => void {
  let timer = setTimeout(fire, ms);
  function stop() { clearTimeout(timer); window.removeEventListener('online', soon); document.removeEventListener('visibilitychange', soon); }
  function fire() { stop(); run(); }
  function soon() { if (document.visibilityState === 'visible') { clearTimeout(timer); timer = setTimeout(fire, Math.random() * 200); } }
  window.addEventListener('online', soon); document.addEventListener('visibilitychange', soon);
  return stop;
}

export function unreachable(error: unknown): boolean {
  const status = (error as { status?: number } | null)?.status;
  return error instanceof TypeError || error instanceof DOMException || status !== undefined && [0, 502, 503, 504].includes(status);
}

export function slowLink(): boolean {
  const link = (navigator as { connection?: { saveData?: boolean; downlink?: number; rtt?: number } }).connection;
  if (link?.saveData || (link?.downlink ?? 10) < 2 || (link?.rtt ?? 0) > 200) return true;
  const loads = (['navigation', 'resource'].flatMap((type) => performance.getEntriesByType(type)) as PerformanceResourceTiming[])
    .filter((r) => r.transferSize > 0 && r.requestStart > 0).sort((a, b) => a.requestStart - b.requestStart);
  if (loads.length && Math.min(...loads.map((r) => r.responseStart - r.requestStart)) > 150) return true;
  let bytes = 0, busy = 0, until = 0;
  for (const r of loads) {
    bytes += r.transferSize;
    busy += Math.max(0, r.responseEnd - Math.max(until, r.requestStart));
    until = Math.max(until, r.responseEnd);
  }
  return bytes > 100_000 && bytes * 8 / busy < 2000;
}
