import { appUrl } from '../app-url';
import { responseError } from './access';

export interface JobStreamEvent { type: string; data: string; seq: number }
interface Follower { after: number; event(e: JobStreamEvent): void; end(error?: unknown): void }
interface Stream { followers: Set<Follower>; events: JobStreamEvent[]; frame?: JobStreamEvent; ctl: AbortController }

const QUIET_MS = 40_000;
const streams = new Map<string, Stream>();

async function read(key: string, id: string, stream: Stream, after: number, logs: boolean, open?: Response, accepted?: (id: string) => void) {
  let error: unknown, quiet: ReturnType<typeof setTimeout> | undefined;
  const heard = () => { clearTimeout(quiet); quiet = setTimeout(() => stream.ctl.abort(), QUIET_MS); };
  heard();
  try {
    const r = open ?? await fetch(appUrl(`/api/jobs/${encodeURIComponent(id)}/events${logs ? '' : '?logs=0'}`), { signal: stream.ctl.signal,
      headers: after >= 0 ? { 'Last-Event-ID': String(after), Accept: 'text/event-stream' } : { Accept: 'text/event-stream' } });
    if (!r.ok) throw await responseError(r);
    if (!r.body || !r.headers.get('content-type')?.includes('text/event-stream')) throw new Error('Oops! Live job updates aren\'t available right now.');
    const reader = r.body.getReader(), decoder = new TextDecoder();
    let buffer = '', last = after;
    try {
      for (;;) {
        const { value, done } = await reader.read();
        heard();
        buffer = (buffer + decoder.decode(value, { stream: !done })).replace(/\r\n/g, '\n');
        let at: number;
        while ((at = buffer.indexOf('\n\n')) >= 0) {
          const block = buffer.slice(0, at); buffer = buffer.slice(at + 2);
          let seq = -1, type = 'message';
          const data: string[] = [];
          for (const line of block.split('\n')) {
            if (line.startsWith('id:')) seq = Number(line.slice(3).trim());
            else if (line.startsWith('event:')) type = line.slice(6).trim();
            else if (line.startsWith('data:')) data.push(line.slice(5).trimStart());
          }
          if (type === 'accepted') { key = `${logs}/${id = JSON.parse(data.join('\n')).id}`; accepted?.(id); continue; }
          if (type === 'frame' && data.length) {
            stream.frame = { type, data: data.join('\n'), seq: last };
            for (const f of [...stream.followers]) f.event(stream.frame);
            continue;
          }
          if (!data.length || !Number.isSafeInteger(seq) || seq <= last) continue;
          last = seq;
          const e = { type, data: data.join('\n'), seq };
          stream.events.push(e);
          for (const f of [...stream.followers]) if (seq > f.after) { f.after = seq; f.event(e); }
        }
        if (buffer.length > 8_388_608) throw new Error('Oops! A progress update from the slicer was too large to read.');
        if (done) break;
      }
    } finally { await reader.cancel().catch(() => {}); reader.releaseLock(); }
  } catch (e) { error = e; } finally { clearTimeout(quiet); }
  if (streams.get(key) === stream) streams.delete(key);
  for (const f of [...stream.followers]) f.end(stream.ctl.signal.aborted ? undefined : error);
}

export function adoptJobStream(open: Response, ctl: AbortController): Promise<string> {
  return new Promise((resolve, reject) => {
    const stream: Stream = { followers: new Set(), events: [], ctl };
    let known = false;
    void read('', '', stream, -1, false, open, (id) => { known = true; streams.set(`false/${id}`, stream); resolve(id); })
      .then(() => { if (!known) reject(new Error('Oops! The slicing service didn\'t answer.')); });
  });
}

export function followJobStream(id: string, after: number, event: (e: JobStreamEvent) => void, end: (error?: unknown) => void, logs = false): () => void {
  const key = `${logs}/${id}`;
  let stream = streams.get(key);
  const follower: Follower = { after, event, end };
  if (!stream) {
    stream = { followers: new Set(), events: [], ctl: new AbortController() };
    streams.set(key, stream);
    stream.followers.add(follower);
    void read(key, id, stream, after, logs);
  } else {
    stream.followers.add(follower);
    for (const e of stream.events) if (e.seq > follower.after) { follower.after = e.seq; event(e); }
    if (stream.frame) event(stream.frame);
  }
  const own = stream;
  return () => {
    if (!own.followers.delete(follower) || own.followers.size) return;
    if (streams.get(key) === own) streams.delete(key);
    own.ctl.abort();
  };
}
