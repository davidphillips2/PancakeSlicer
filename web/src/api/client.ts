import { appUrl } from '../app-url';
import { submissionHeaders } from '../flow/submission';
import { accessNotice, bootstrapAccessToken, failureCode, mutation, responseError } from './access';
import { attachFiles, postJob, type SliceInput } from './blobs';
import { readHealth } from './health';
import { adoptJobStream, followJobStream, type JobStreamEvent } from './job-stream';
import { sessionId } from './session';
import { backoffDelay, OUTAGE_MS, unreachable, whenReachable } from './reconnect';
import type { Config, JobRequest, JobStatus, ProgressEvent } from './types';
import { DEMO, NO_ENGINE } from '../demo/config';

export interface Api {
  mock: boolean;
  submit(req: JobRequest, signal?: AbortSignal, onUpload?: (fraction: number) => void): Promise<string>;
  status(id: string): Promise<JobStatus>;
  events(id: string, on: { progress(e: ProgressEvent): void; done(s: JobStatus): void; error(msg: string, code: string): void; log?(stream: string, line: string): void; result?(s: JobStatus): void; frame?(data: string): void }): () => void;
  cancel(id: string, quiet?: boolean): Promise<void>;
  claim(id: string): Promise<boolean>;
  downloadUrl(id: string, format?: 'gcode' | 'gcode.3mf'): string;
  movesUrl(id: string): string;
}

async function json<T>(r: Response): Promise<T> {
  if (!r.ok) throw await responseError(r);
  return r.json() as Promise<T>;
}

export function parseProgress(data: string): ProgressEvent | null {
  try {
    const j = JSON.parse(data);
    const value = j?.pct ?? j?.percent ?? j?.progress;
    const pct = typeof value === 'number' || typeof value === 'string' && value.trim() ? Number(value) : NaN;
    if (j && typeof j === 'object' && Number.isFinite(pct)) return { stage: String(j.stage ?? j.message ?? ''), pct, message: j.message };
  } catch {
  }
  const m = /^\s*progress\s+(\S+)\s+(-?\d+(?:\.\d+)?)\s*$/.exec(data);
  return m && Number.isFinite(Number(m[2])) ? { stage: m[1], pct: Number(m[2]) } : null;
}

const statusRequests = new Map<string, Promise<JobStatus>>();

function isTerminalState(data: string) {
  try { return ['done', 'failed', 'canceled'].includes(JSON.parse(data)?.state); } catch { return false; }
}

const refusal = (code: string, message: string) => Object.assign(new Error(message), { code });

const realApi: Api = {
  mock: false,
  async submit(req, signal, onUpload) {
    if (DEMO) throw new Error(NO_ENGINE);
    const { files, library, project, preview_budget, plan_tops, stress_preview, strength_orient, uploaded, ...settings } = req;
    if (!library.printer) throw refusal('slice_refused', 'Pick a printer first to get started.');
    if (!library.print) throw refusal('slice_refused', 'Pick a print profile first.');
    if (uploaded) {
      const ctl = new AbortController();
      signal?.addEventListener('abort', () => ctl.abort(), { once: true });
      const r = await fetch(appUrl('/api/jobs'), { method: 'POST', signal: ctl.signal, body: JSON.stringify({ ...settings, library: { ...library, project }, files: uploaded }),
        headers: { 'Content-Type': 'application/json', Accept: 'text/event-stream', 'X-Orca-Session': sessionId } });
      if (!r.ok) throw await responseError(r);
      return adoptJobStream(r, ctl);
    }
    const fd: SliceInput = { ...settings, library: { ...library, project }, budget: preview_budget };
    await attachFiles(fd, files, signal, onUpload, req.priority === 'speculative');
    const quiet = req.preview_budget !== undefined || !!req.plan_tops || !!stress_preview || !!strength_orient || req.priority === 'speculative';
    const url = strength_orient ? appUrl('/api/stress/orient') : stress_preview ? appUrl('/api/stress/preview') : req.plan_tops ? appUrl('/api/top-surfaces/plan') : req.preview_budget !== undefined ? appUrl('/api/patch-preview') : appUrl('/api/jobs');
    const j = await json<{ id: string }>(await postJob(fd, url, { headers: submissionHeaders(req), retry: !quiet, signal, quiet }));
    return j.id;
  },
  status(id) {
    let pending = statusRequests.get(id);
    if (!pending) {
      pending = fetch(appUrl(`/api/jobs/${id}?request=0`), { signal: AbortSignal.timeout(15_000) }).then((r) => json<JobStatus>(r)).finally(() => statusRequests.delete(id));
      statusRequests.set(id, pending);
    }
    return pending;
  },
  events(id, on) {
    let finished = false, disposed = false, checking = false, resulted = false, last = -1;
    let reason: string | undefined, reasonCode: string | undefined, stop = () => {}, cancelRetry = () => {}, attempt = 0, lostAt = 0;
    const close = () => { finished = true; stop(); cancelRetry(); };
    const finish = async (reconnect = false) => {
      if (finished || checking) return;
      checking = true;
      try {
        const s = await realApi.status(id);
        if (disposed) return;
        attempt = lostAt = 0;
        if (s.state === 'queued' || s.state === 'running') {
          cancelRetry = whenReachable(1000, reconnect ? follow : () => void finish());
          return;
        }
        close();
        if (s.state === 'done') on.done(s);
        else on.error(s.error ?? `job ${s.state}`, s.error_code ?? (s.state === 'canceled' ? 'job_canceled' : 'slice_failed'));
      } catch (e) {
        if (disposed) return;
        lostAt ||= Date.now();
        if (unreachable(e) && Date.now() - lostAt < OUTAGE_MS) cancelRetry = whenReachable(backoffDelay(attempt++), () => void finish(reconnect));
        else {
          close();
          on.error(reason ?? String(e), reasonCode ?? failureCode(e));
        }
      } finally {
        checking = false;
      }
    };
    const receive = (e: JobStreamEvent) => {
      if (finished) return;
      if (e.type === 'frame') {
        try { on.frame?.(String(JSON.parse(e.data).data)); } catch {}
        return;
      }
      last = e.seq;
      switch (e.type) {
        case 'message': case 'progress': case 'state': {
          const p = parseProgress(e.data);
          if (p) on.progress(p);
          if (isTerminalState(e.data)) void finish();
          return;
        }
        case 'queue':
          try {
            const position = Number(JSON.parse(e.data).queue_position);
            if (position > 0) on.progress({ stage: 'queued', pct: 0, queuePosition: position });
          } catch {
          }
          return;
        case 'log':
          try {
            const j = JSON.parse(e.data);
            on.log?.(String(j.stream ?? ''), String(j.line ?? ''));
          } catch {
          }
          return;
        case 'result':
          if (!on.result || resulted) return;
          resulted = true;
          void realApi.status(id).then((s) => { if (!finished && !disposed && s.record) on.result!(s); }).catch(() => undefined);
          return;
        case 'done': case 'end': case 'complete': case 'failed': case 'error_event':
          try {
            const data = JSON.parse(e.data);
            reason = data.error || reason;
            reasonCode = data.error_code || reasonCode;
          } catch {
          }
          void finish();
      }
    };
    const follow = () => { if (!finished && !disposed) stop = followJobStream(id, last, receive, () => void finish(true), !!on.log); };
    follow();
    return () => {
      disposed = true;
      close();
    };
  },
  async cancel(id, quiet = false) {
    await (await mutation(appUrl(`/api/jobs/${id}`), { method: 'DELETE' }, false, undefined, undefined, quiet)).text();
  },
  async claim(id) {
    try { await mutation(appUrl(`/api/jobs/${id}/claim`), { method: 'POST' }, false, undefined, undefined, true); return true; }
    catch (e) { return unreachable(e); }
  },
  downloadUrl: (id, format) => appUrl(`/api/jobs/${id}/download${format ? `?format=${encodeURIComponent(format)}` : ''}`),
  movesUrl: (id) => appUrl(`/api/jobs/${id}/moves`),
};


export interface SurfaceArtifactManifest {
  validated: boolean;
  preview_ready?: boolean;
  print_qualified?: boolean;
  backend?: string;
  source_sha?: string;
  binary_sha256: string;
  resources_sha256: string;
  features: { curved_tops?: boolean; nonplanar_wave?: boolean };
  wave_modes?: string[];
}
export let toolArtifactManifest: SurfaceArtifactManifest | undefined;
let accessTokens = false;
export const serverUsesAccessTokens = () => accessTokens;
export function applyHealth(health: { artifact_manifest?: SurfaceArtifactManifest; access_required?: boolean; access_tokens?: boolean }) {
  toolArtifactManifest = health.artifact_manifest;
  accessTokens = health.access_tokens === true || health.access_required === true;
}
const validatedSurface = (feature: 'curved_tops' | 'nonplanar_wave') => (toolArtifactManifest?.preview_ready ?? toolArtifactManifest?.validated) === true
  && /^[a-f0-9]{64}$/i.test(toolArtifactManifest?.binary_sha256 ?? '')
  && /^[a-f0-9]{64}$/i.test(toolArtifactManifest?.resources_sha256 ?? '')
  && toolArtifactManifest?.features?.[feature] === true;
export const canCurvedTops = () => validatedSurface('curved_tops');
export const canSurfaceWaves = (mode = 'whole') => validatedSurface('nonplanar_wave') && toolArtifactManifest?.wave_modes?.includes(mode) === true;

export function surfaceConfigBlocker(config: Config): string | undefined {
  if (String(config.nonplanar_mode) === 'nonplanar_top' && !canCurvedTops()) return 'Curved layers aren\'t validated in this engine build.';
  const wave = String(config.nonplanar_wave ?? 'off');
  if (wave !== 'off' && !canSurfaceWaves(wave)) return 'Rippled top surfaces aren\'t validated in this engine build.';
}

function guardedApi(api: Api): Api {
  return { ...api, async submit(request, signal, onUpload) {
    if (request.output !== '3mf' && !request.force_planar) {
      const objects = [...request.plate?.objects ?? [], ...request.project_edits?.filter((e) => e.op === 'add_object') ?? []];
      const configs: Config[] = [request.project.machine ?? {}, request.project.process ?? {}, ...request.project.filaments ?? [], request.project_settings ?? {},
        ...request.plate?.plates?.map((p) => p.settings) ?? [],
        ...objects.flatMap((o) => [o.settings ?? {}, ...o.volumes?.map((v) => v.settings ?? {}) ?? [], ...o.ranges?.map((r) => r.settings) ?? []]),
        ...request.project_edits?.flatMap((e) => 'settings' in e ? [e.settings ?? {}] : []) ?? []];
      for (const config of configs) {
        const reason = surfaceConfigBlocker(config);
        if (reason) throw new Error(reason);
      }
    }
    return api.submit(request, signal, onUpload);
  } };
}

export async function connect(timeoutMs = 1500): Promise<Api> {
  await bootstrapAccessToken();
  try {
    const r = await readHealth(timeoutMs);
    const type = r.headers.get('content-type') ?? '';
    if (r.ok && type.includes('json')) {
      const health = await r.json() as { artifact_manifest?: SurfaceArtifactManifest; access_required?: boolean };
      applyHealth(health);
      if (health.access_required) accessNotice({ status: 401, message: 'Access token needed.' });
      return guardedApi(realApi);
    }
  } catch {
  }
  throw new Error('Oops! We lost connection to the slicing service. Reconnect and give it another try.');
}
