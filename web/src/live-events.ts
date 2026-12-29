import { appUrl } from './app-url';
import { serviceAnswered } from './api/access';
import { librarySync } from './flow/library-sync';
import { getState } from './state/store';

export type LiveEvent = 'connections' | 'project' | 'down' | 'up';

const STALE_MS = 15_000, CHECK_MS = 2_000, PROBE_MS = 8_000, REST_MS = 60_000;
const handlers = new Map<LiveEvent, Set<(data: string) => void>>();
let started = false, resting = false, cursor = '', connections = '';
let restTimer: ReturnType<typeof setTimeout> | undefined;

function deliver(type: LiveEvent, data: string) {
  if (type === 'down') librarySync.send({ type: 'STREAM_LOST' });
  else if (librarySync.get().value === 'reconnecting') librarySync.send({ type: 'STREAM_BACK' });
  if (type === 'connections') connections = data;
  handlers.get(type)?.forEach((h) => h(data));
}
function patched(data: string): string | null {
  if (!connections) return null;
  type Row = { printer: string };
  const snap = JSON.parse(connections) as { status: Row[]; transfers: unknown[] }, change = JSON.parse(data) as { status?: Row[]; transfers?: unknown[] };
  const rows = new Map(change.status?.map((s) => [s.printer, s]));
  return JSON.stringify({ ...snap, status: snap.status.map((s) => rows.get(s.printer) ?? s), transfers: change.transfers ?? snap.transfers });
}

let current: { source: EventSource; watch: ReturnType<typeof setInterval>; probe(): void } | null = null;
function close() { if (current) { current.source.close(); clearInterval(current.watch); current = null; } }
function open() {
  close();
  resting = false;
  if (document.visibilityState === 'hidden') { clearTimeout(restTimer); restTimer = setTimeout(rest, REST_MS); }
  const resume = cursor && connections ? `&after=${encodeURIComponent(cursor)}` : '';
  const source = new EventSource(appUrl(`/api/events?deltas=1${resume}`));
  let heard = Date.now();
  const lost = () => {
    if (current?.source !== source) return;
    close();
    deliver('down', '');
  };
  let checked = Date.now();
  const watch = setInterval(() => {
    const now = Date.now(), slept = now - checked > 2 * CHECK_MS;
    checked = now;
    if (document.visibilityState === 'hidden' || slept) { heard = Math.max(heard, now - CHECK_MS); return; }
    if (now - heard > STALE_MS) lost();
  }, CHECK_MS);
  current = { source, watch, probe: () => { heard = Math.min(heard, Date.now() - STALE_MS + PROBE_MS); } };
  const alive = () => { heard = Date.now(); serviceAnswered(); if (librarySync.get().value === 'reconnecting') deliver('up', ''); };
  const on = (type: string, act: (data: string) => void) => source.addEventListener(type, (e) => {
    cursor = (e as MessageEvent<string>).lastEventId || cursor;
    alive(); act((e as MessageEvent<string>).data);
  });
  source.addEventListener('ping', alive);
  on('connections', (data) => deliver('connections', data));
  on('project', (data) => deliver('project', data));
  for (const type of ['status', 'transfers']) on(type, (data) => {
    const full = patched(data);
    if (full) deliver('connections', full);
  });
  source.onerror = lost;
}

function rest() {
  if (document.visibilityState !== 'hidden' || !current) return;
  if (getState().printerConnections.transfers.some((t) => t.state === 'uploading' || t.state === 'starting')) { restTimer = setTimeout(rest, REST_MS); return; }
  close();
  resting = true;
}
function wake() {
  clearTimeout(restTimer);
  if (document.visibilityState === 'hidden') { restTimer = setTimeout(rest, REST_MS); return; }
  if (resting) open();
  else if (librarySync.get().value === 'reconnecting') librarySync.send({ type: 'WAKE' });
  else current?.probe();
}
function leave() { if (current) { close(); resting = true; } }

function start() {
  if (started || import.meta.env.MODE === 'demo') return;
  started = true;
  librarySync.send({ type: 'STREAM_OPENER', open });
  window.addEventListener('pagehide', leave);
  document.addEventListener('freeze', leave);
  document.addEventListener('resume', wake);
  document.addEventListener('visibilitychange', wake);
  window.addEventListener('online', wake);
  window.addEventListener('pageshow', (e) => { if (e.persisted) wake(); });
  open();
}

export function onLiveEvent(type: LiveEvent, handler: (data: string) => void): () => void {
  let set = handlers.get(type);
  if (!set) handlers.set(type, set = new Set());
  set.add(handler);
  if (type === 'connections' && connections) handler(connections);
  start();
  return () => { set!.delete(handler); };
}
