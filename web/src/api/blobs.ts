import { appUrl } from '../app-url';
import type { JobLibrary, ProjectValues } from './types';
import { mutation, type ApiError, type NoticeOwner } from './access';
import { hashBlob } from '../hash';

export interface JobFile { name: string; blob: Blob }

const digests = new WeakMap<Blob, Promise<string>>();
const present = new Set<string>();
export interface SliceInput {
  files?: { name: string; sha256: string }[];
  library?: JobLibrary & { project?: ProjectValues };
  [key: string]: unknown;
}
const inputFiles = new WeakMap<SliceInput, Map<string, Blob>>();

export function blobDigest(blob: Blob): Promise<string> {
  let digest = digests.get(blob);
  if (!digest) {
    digest = hashBlob(blob);
    digests.set(blob, digest);
    digest.catch(() => digests.delete(blob));
  }
  return digest;
}

interface Upload { done: Promise<void>; controller: AbortController; listeners: Set<(fraction: number) => void>; fraction: number }
const uploads = new Map<string, Upload>();
const canceled = () => new Error('Slicing canceled');

function startUpload(sum: string, blob: Blob, owner?: NoticeOwner, quiet = false): Upload {
  const controller = new AbortController();
  const entry: Upload = { done: Promise.resolve(), controller, listeners: new Set(), fraction: 0 };
  const progress = (fraction: number) => { entry.fraction = fraction; entry.listeners.forEach((listener) => listener(fraction)); };
  entry.done = mutation(appUrl(`/api/blobs/${sum}`), { method: 'PUT', body: blob }, false, controller.signal, progress, quiet, owner)
    .then(() => { present.add(sum); })
    .finally(() => { if (uploads.get(sum) === entry) uploads.delete(sum); });
  uploads.set(sum, entry);
  return entry;
}

export function uploadContent(sum: string, blob: Blob, { signal, onUpload, owner, quiet }: { signal?: AbortSignal; onUpload?: (fraction: number) => void; owner?: NoticeOwner; quiet?: boolean } = {}): Promise<void> {
  if (signal?.aborted) return Promise.reject(canceled());
  if (present.has(sum)) return Promise.resolve();
  const entry = uploads.get(sum) ?? startUpload(sum, blob, owner, quiet);
  const listener = (fraction: number) => onUpload?.(fraction);
  entry.listeners.add(listener);
  listener(entry.fraction);
  return new Promise((resolve, reject) => {
    const leave = () => { entry.listeners.delete(listener); signal?.removeEventListener('abort', abort); };
    const abort = () => {
      leave();
      if (!entry.listeners.size) {
        if (uploads.get(sum) === entry) uploads.delete(sum);
        entry.controller.abort();
      }
      reject(canceled());
    };
    signal?.addEventListener('abort', abort, { once: true });
    entry.done.then(() => { leave(); resolve(); }, (error) => { leave(); reject(error); });
  });
}

async function upload(blobs: Map<string, Blob>, signal?: AbortSignal, onUpload?: (fraction: number) => void, quiet = false) {
  const total = [...blobs.values()].reduce((n, b) => n + b.size, 0) || 1;
  const sent = new Map<string, number>();
  const report = () => onUpload?.([...sent.values()].reduce((a, b) => a + b, 0) / total);
  const queue = [...blobs];
  await Promise.all(Array.from({ length: Math.min(3, queue.length) }, async () => {
    for (let next = queue.shift(); next; next = queue.shift()) {
      const [sum, blob] = next;
      await uploadContent(sum, blob, { signal, quiet, onUpload: (f) => { sent.set(sum, f * blob.size); report(); } });
      sent.set(sum, blob.size);
      report();
    }
  }));
}

export async function attachFiles(fd: SliceInput, files: JobFile[], signal?: AbortSignal, onUpload?: (fraction: number) => void, quiet = false) {
  const sums = await Promise.all(files.map((f) => blobDigest(f.blob)));
  const blobs = new Map(sums.map((sum, i) => [sum, files[i].blob]));
  const unknown = [...blobs.keys()].filter((sum) => !present.has(sum));
  if (unknown.length) {
    const r = await mutation(appUrl('/api/blobs/missing'), { method: 'POST', headers: { 'Content-Type': 'application/json' }, body: JSON.stringify({ sha256: unknown }) }, false, signal, undefined, quiet);
    const { missing } = await r.json() as { missing: string[] };
    for (const sum of unknown) if (!missing.includes(sum)) present.add(sum);
    await upload(new Map(missing.map((sum) => [sum, blobs.get(sum)!])), signal, onUpload, quiet);
  }
  onUpload?.(1);
  fd.files = files.map((f, i) => ({ name: f.name, sha256: sums[i] }));
  inputFiles.set(fd, blobs);
}

export async function postJob(fd: SliceInput, url = appUrl('/api/jobs'), init: { headers?: HeadersInit; retry?: boolean; signal?: AbortSignal; quiet?: boolean } = {}) {
  const headers = new Headers(init.headers);
  headers.set('Content-Type', 'application/json');
  const post = () => mutation(url, { method: 'POST', headers, body: JSON.stringify(fd) }, init.retry, init.signal, undefined, init.quiet);
  try {
    return await post();
  } catch (error) {
    const blobs = inputFiles.get(fd);
    if (!blobs || (error as ApiError).code !== 'blob_missing') throw error;
    const missing = ((error as ApiError).missing ?? [...blobs.keys()]).filter((sum) => blobs.has(sum));
    missing.forEach((sum) => present.delete(sum));
    await upload(new Map(missing.map((sum) => [sum, blobs.get(sum)!])), init.signal, undefined, init.quiet);
    return post();
  }
}

export async function withBlobs<T>(meshes: Blob[], post: (sums: string[]) => Promise<T>, signal?: AbortSignal): Promise<T> {
  await attachFiles({}, meshes.map((blob, i) => ({ name: `mesh${i}.stl`, blob })), signal);
  const sums = await Promise.all(meshes.map(blobDigest));
  try {
    return await post(sums);
  } catch (error) {
    if ((error as ApiError).code !== 'blob_missing') throw error;
    const blobs = new Map(sums.map((sum, i) => [sum, meshes[i]]));
    const missing = ((error as ApiError).missing ?? sums).filter((sum) => blobs.has(sum));
    missing.forEach((sum) => present.delete(sum));
    await upload(new Map(missing.map((sum) => [sum, blobs.get(sum)!])), signal);
    return post(sums);
  }
}
