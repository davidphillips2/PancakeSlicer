import { useSyncExternalStore } from 'react';
import { checkForUpdates } from '../update-check';
import { appUrl } from '../app-url';
import { mutation, responseError } from '../api/access';

export type SettingValue = number | boolean | string | string[];
export interface ServerSetting {
  value: SettingValue; default: SettingValue; source: 'default' | 'saved' | 'env' | 'flag'; lockedByEnv: boolean; lockedBy?: string; supported: boolean;
  kind: 'int' | 'bool' | 'choice' | 'list' | 'text'; unit?: string; min?: number; max?: number; choices?: string[]; restart?: boolean; pending?: boolean;
}
export interface ServerSettings {
  mode: 'server' | 'desktop';
  settings: Record<string, ServerSetting>;
  server: { started: string; listen: string; platform: string; cpus: number; go: string };
}
interface Snapshot { state: 'idle' | 'loading' | 'ready' | 'missing' | 'failed'; data?: ServerSettings; error?: string; errors: Record<string, string> }

let snapshot: Snapshot = { state: 'idle', errors: {} };
const listeners = new Set<() => void>();
const publish = (patch: Partial<Snapshot>) => { snapshot = { ...snapshot, ...patch }; listeners.forEach((l) => l()); };
const subscribe = (l: () => void) => { listeners.add(l); return () => { listeners.delete(l); }; };
export const useServerSettings = () => useSyncExternalStore(subscribe, () => snapshot);
export const serverSettings = () => snapshot;

const edits = new Map<string, SettingValue | null>();
const message = (e: unknown) => (e instanceof Error ? e.message : String(e)).replace(/^Oops! /, '');

function withEdits(data: ServerSettings): ServerSettings {
  if (!edits.size) return data;
  const settings = { ...data.settings };
  for (const [key, value] of edits) if (settings[key]) settings[key] = { ...settings[key], value: value ?? settings[key].default, source: value === null ? 'default' : 'saved' };
  return { ...data, settings };
}

let reading: Promise<void> | null = null;
export function loadServerSettings(): Promise<void> {
  return reading ??= (async () => {
    if (snapshot.state !== 'ready') publish({ state: 'loading' });
    try {
      const r = await fetch(appUrl('/api/settings'), { signal: AbortSignal.timeout(15_000) });
      if (r.status === 404) return publish({ state: 'missing', data: undefined });
      if (!r.ok) throw await responseError(r);
      publish({ state: 'ready', data: withEdits(await r.json() as ServerSettings), error: undefined });
    } catch (e) {
      if (snapshot.state !== 'ready') publish({ state: 'failed', error: message(e) });
    }
  })().finally(() => { reading = null; });
}

let writing: Promise<unknown> = Promise.resolve();
export function saveServerSetting(key: string, value: SettingValue | null): Promise<void> {
  if (!snapshot.data) return Promise.resolve();
  const confirmed = snapshot.data;
  edits.set(key, value);
  const { [key]: _, ...errors } = snapshot.errors;
  publish({ data: withEdits(confirmed), errors });
  const send = async () => {
    try {
      const r = await mutation(appUrl('/api/settings'), { method: 'PATCH', headers: { 'Content-Type': 'application/json' }, body: JSON.stringify({ [key]: value }) }, false, undefined, undefined, true);
      const data = await r.json() as ServerSettings;
      if (edits.get(key) === value) edits.delete(key);
      publish({ data: withEdits(data) });
      if (key === 'release_feed') void checkForUpdates();
    } catch (e) {
      if (edits.get(key) !== value) return;
      edits.delete(key);
      publish({ errors: { ...snapshot.errors, [key]: message(e) } });
      if (snapshot.data) publish({ data: { ...snapshot.data, settings: { ...snapshot.data.settings, [key]: confirmed.settings[key] } } });
      void loadServerSettings();
    }
  };
  const done = writing.then(send, send);
  writing = done;
  return done;
}

export interface StorageItem { id: 'projects' | 'library' | 'jobs' | 'stage_cache' | 'result_cache' | 'preview_cache' | 'uploads'; bytes: number; cache?: boolean }
export interface Storage { items: StorageItem[]; jobs: number; free?: number; total?: number }

async function answer<T>(r: Response): Promise<T> {
  if (!r.ok) throw await responseError(r);
  return r.json() as Promise<T>;
}
const quiet = (path: string, init: RequestInit) => mutation(appUrl(path), init, false, undefined, undefined, true);
export const readStorage = async () => answer<Storage>(await fetch(appUrl('/api/storage')));
export const clearStorage = async (what: 'caches' | 'jobs') => answer<Storage>(await quiet(`/api/storage/${what}`, { method: 'DELETE' }));

export interface BackupReport { settings: number; profiles: number; preferences: boolean; heads: number; printers: number; skipped: string[] }
export const importBackup = async (file: File) => answer<BackupReport>(await quiet('/api/backup', { method: 'POST', body: file }));

export async function readLog(lines: number): Promise<string> {
  const r = await fetch(appUrl(`/api/logs?lines=${lines}`));
  if (!r.ok) throw await responseError(r);
  return r.text();
}

export function saveFrom(path: string) {
  const a = document.createElement('a');
  a.href = appUrl(path);
  a.download = '';
  document.body.appendChild(a);
  a.click();
  a.remove();
}

export interface Health { engine_state?: string; reason?: string; queued?: number; running?: number; artifact_manifest?: { source_sha?: string; backend?: string } }
export const readHealthNow = async () => answer<Health>(await fetch(appUrl('/api/healthz'), { cache: 'no-store' }));
