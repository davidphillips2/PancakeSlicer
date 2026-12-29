import { appUrl } from '../app-url';
import { mutation, responseError, type NoticeOwner } from '../api/access';
import { uploadContent } from '../api/blobs';
import { documentText, parseDocument } from './wire';
import { readHealth } from '../api/health';

const STALL_MS = 30_000, SLOWEST_BYTES_PER_MS = 8;
const bodySize = (body: RequestInit['body']) => typeof body === 'string' ? body.length : body instanceof Blob ? body.size : 0;
async function patientFetch(path: string, init: RequestInit): Promise<Response> {
  const ctl = new AbortController(), outer = init.signal;
  const stop = () => ctl.abort(outer?.reason);
  let timer: ReturnType<typeof setTimeout> | undefined;
  const heard = () => { clearTimeout(timer); timer = setTimeout(() => ctl.abort(new DOMException('Oops! The slicing service went quiet — give it another try.', 'TimeoutError')), STALL_MS); };
  const end = () => { clearTimeout(timer); outer?.removeEventListener('abort', stop); };
  if (outer?.aborted) stop(); else outer?.addEventListener('abort', stop, { once: true });
  heard();
  try {
    const response = await fetch(path, { ...init, signal: ctl.signal });
    if (!response.body || !response.ok) { end(); return response; }
    heard();
    const reader = response.body.getReader();
    const body = new ReadableStream<Uint8Array>({
      async pull(out) {
        try {
          const { value, done } = await reader.read();
          if (done) { end(); out.close(); } else { heard(); out.enqueue(value); }
        } catch (error) { end(); out.error(error); }
      },
      cancel(reason) { end(); return reader.cancel(reason); },
    });
    return new Response(body, { status: response.status, statusText: response.statusText, headers: response.headers });
  } catch (error) { end(); throw error; }
}

function serviceError(error: unknown) {
  const { status, code } = (error ?? {}) as { status?: number; code?: string };
  const name = code === 'revision_conflict' || code === 'draft_conflict' ? 'ProjectConflictError' : status === 410 ? 'ProjectDeletedError'
    : status === 507 ? 'QuotaExceededError' : 'ProjectServiceError';
  return Object.assign(error instanceof DOMException ? new TypeError(error.message) : error instanceof Error ? error : new Error(String(error)), { name });
}
export async function serviceRequest(path: string, init: RequestInit = {}, missing = false, owner?: NoticeOwner, onUpload?: (fraction: number) => void): Promise<Response | null> {
  try {
    const write = init.method && init.method !== 'GET' && init.method !== 'HEAD';
    const request = { cache: write ? 'no-store' as const : 'no-cache' as const, ...init };
    const response = write ? await mutation(path, { ...request, signal: init.signal ?? (onUpload ? undefined : AbortSignal.timeout(STALL_MS + bodySize(init.body) / SLOWEST_BYTES_PER_MS)) }, false, undefined, onUpload, false, owner) : await patientFetch(path, request);
    if (missing && response.status === 404) return null;
    if (!response.ok) throw await responseError(response);
    return response;
  } catch (error) {
    if (missing && (error as { status?: number } | null)?.status === 404) return null;
    throw serviceError(error);
  }
}
export async function serviceJson<T>(path: string, init?: RequestInit, missing = false, owner?: NoticeOwner): Promise<T | null> {
  const response = await serviceRequest(path, init, missing, owner);
  return response && parseDocument<T>(await response.text());
}
export function jsonWrite(method: 'PUT' | 'POST' | 'PATCH' | 'DELETE', value: unknown): RequestInit {
  return { method, headers: { 'Content-Type': 'application/json' }, body: documentText(value) };
}
export const routeKey = (key: string) => encodeURIComponent(key);

const assets = new Map<string, { sent: Promise<unknown>; at: number }>();
const stored = new Set<string>();
export const assetsStored = (keys: readonly string[]) => keys.every((key) => stored.has(key));
const assetFresh = 24 * 60 * 60 * 1000;
const immutableAsset = /^sha256-[0-9a-f]{64}$/;
export const forgetAssets = (keys: readonly string[]) => keys.forEach((key) => { assets.delete(key); stored.delete(key); });
const assetPath = (key: string) => appUrl(`/api/assets/${routeKey(key)}`);
async function assetStored(sum: string): Promise<boolean> {
  const answer = await serviceJson<{ missing: string[] }>(appUrl('/api/assets/missing'), jsonWrite('POST', { sha256: [sum] }), false, 'project');
  return !!answer && !answer.missing.includes(sum);
}
async function sendAsset(key: string, blob: Blob) {
  const sum = /^sha256-([0-9a-f]{64})$/.exec(key)?.[1];
  if (sum) {
    if (await assetStored(sum)) return;
    try { await uploadContent(sum, blob, { owner: 'project' }); }
    catch (error) { if ((error as { status?: number }).status !== 413) throw serviceError(error); }
    if (await assetStored(sum)) return;
  }
  const response = await serviceRequest(assetPath(key), { method: 'PUT', body: blob }, false, 'project', () => {});
  await response?.text();
}
export function putAsset(key: string, blob: Blob): Promise<unknown> {
  const known = assets.get(key);
  if (known && Date.now() - known.at < assetFresh) return known.sent;
  const at = Date.now();
  const sent: Promise<unknown> = sendAsset(key, blob).then(() => { stored.add(key); }).catch((error) => { if (assets.get(key)?.sent === sent) assets.delete(key); throw error; });
  assets.set(key, { sent, at });
  return sent;
}
export async function readAsset(key: string, signal?: AbortSignal): Promise<Blob | null> {
  const at = Date.now();
  const response = await serviceRequest(assetPath(key), { signal, ...(immutableAsset.test(key) ? { cache: 'default' as const } : {}) }, true);
  if (!response) return null;
  try {
    const blob = await response.blob();
    assets.set(key, { sent: Promise.resolve(), at }); stored.add(key);
    return blob;
  } catch (error) { throw serviceError(error); }
}

let workspaceService: Promise<void> | null = null;
export function requireWorkspaceService(): Promise<void> {
  workspaceService ??= readHealth(15_000).then(async response => {
    if (!response.ok) throw Object.assign(new Error('Oops! The slicing service isn\'t reachable right now.'), { status: response.status });
    if ((await response.json()).workspace_schema !== 1)
      throw new Error('This version of the app needs an updated slicing service. Don\'t worry—your projects, drafts, and preferences are safe! Update the service and try again.');
  }).catch(error => { workspaceService = null; throw error; });
  return workspaceService;
}
