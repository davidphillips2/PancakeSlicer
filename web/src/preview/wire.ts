const WAITS = [250, 1000, 2000, 4000, 8000, 15000];
const transient = (status: number) => [408, 425, 429, 502, 503, 504].includes(status) || status >= 520;
const BUFFER = 64 << 20;

export interface Wire { changed: boolean }

let wake: (() => void) | null = null;
export const wakeWire = () => wake?.();

const pause = (attempt: number) => new Promise<boolean>((resolve) => {
  const end = (woken: boolean) => { clearTimeout(timer); wake = null; resolve(woken); };
  const timer = setTimeout(() => end(false), WAITS[Math.min(attempt, WAITS.length - 1)] * (0.75 + Math.random() / 2));
  wake = () => end(true);
});

export async function openWire(url: URL, wire: Wire): Promise<{ body: ReadableStream<Uint8Array>; total: number }> {
  let reader: ReadableStreamDefaultReader<Uint8Array>;
  let received = 0, total = 0, skip = 0, attempt = 0;
  let etag: string | null = null, encoded = false;

  const backOff = async () => { attempt = await pause(attempt) ? 0 : attempt + 1; };

  const request = async () => {
    for (;; await backOff()) {
      const last = !received && attempt >= WAITS.length;
      const ranged = received && !encoded && etag && !etag.startsWith('W/');
      let r: Response;
      try {
        r = await fetch(url, ranged ? { headers: { Range: `bytes=${received}-`, 'If-Range': etag! } } : undefined);
      } catch (err) {
        if (last) throw err;
        continue;
      }
      const portal = received > 0 && r.ok && !!r.headers.get('content-type')?.startsWith('text/html');
      if (last || !portal && !transient(r.status)) return r;
      r.body?.cancel().catch(() => {});
    }
  };

  const connect = async () => {
    const r = await request();
    const range = /^bytes (?:(\d+)-\d+|\*)\/(\d+)$/.exec(r.headers.get('content-range') ?? '');
    if (received && r.status === 416 && Number(range?.[2]) === received) return false;
    if (!r.ok || !r.body) throw new Error(`${r.status} ${r.statusText} for ${url.pathname}`);
    const tag = r.headers.get('etag');
    const length = Number(r.headers.get('content-length') ?? 0);
    const other = tag ? tag !== etag : r.status === 206 || etag !== null || !encoded && !!total && !!length && length !== total;
    if (received && (other || r.status === 206 && Number(range?.[1]) !== received)) {
      wire.changed = true;
      r.body.cancel().catch(() => {});
      throw new Error('toolpaths changed while loading');
    }
    etag = tag;
    encoded = !!r.headers.get('content-encoding');
    skip = r.status === 206 ? 0 : received;
    total = r.status === 206 ? Number(range![2]) : encoded ? 0 : length;
    reader = r.body.getReader();
    return true;
  };

  await connect();
  const body = new ReadableStream<Uint8Array>({
    async pull(c) {
      for (;;) {
        let part: ReadableStreamReadResult<Uint8Array>;
        try {
          part = await reader.read();
          if (part.done && (skip || received < total)) throw new Error('connection closed early');
        } catch {
          await backOff();
          if (!await connect()) return c.close();
          continue;
        }
        if (part.done) return c.close();
        const known = Math.min(skip, part.value.length);
        skip -= known;
        if (known === part.value.length) continue;
        received += part.value.length - known;
        attempt = 0;
        return c.enqueue(known ? part.value.subarray(known) : part.value);
      }
    },
    cancel: (reason) => reader.cancel(reason),
  }, new ByteLengthQueuingStrategy({ highWaterMark: BUFFER }));
  return { body, total };
}
