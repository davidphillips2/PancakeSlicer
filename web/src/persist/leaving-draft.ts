import { gzipSync, strToU8 } from 'fflate';
import { appUrl } from '../app-url';
import { sessionId } from '../api/session';
import type { Doc } from '../state/history';
import { projectId } from './identity';
import type { DraftRef, ProjectDraftMeta } from './drafts';
import { assetsStored, routeKey } from './service';
import { encodeNow, nameOf, plateCount } from './session';
import { documentText } from './wire';

const KEEPALIVE_BYTES = 60_000;

export function sendLeavingDraft(checkpoint: DraftRef, owner: string, project: string, baseRevision: number, document: Doc, editedAt: number, supersedes: readonly DraftRef[]): boolean {
  const packed = encodeNow(document);
  if (!packed || !assetsStored([...packed.blobs.keys()])) return false;
  const metadata: ProjectDraftMeta = { ...checkpoint, owner, projectId: project, baseRevision, name: nameOf(document), objects: plateCount(document),
    updatedAt: Date.now(), editedAt, kind: 'dirty', failure: null };
  const body = gzipSync(strToU8(documentText({ operationId: projectId(), sequence: checkpoint.sequence, document: { ...metadata, doc: packed.stored }, metadata, supersedes })));
  if (body.byteLength > KEEPALIVE_BYTES) return false;
  void fetch(appUrl(`/api/drafts/${routeKey(checkpoint.id)}`), { method: 'PUT', keepalive: true, body,
    headers: { 'Content-Type': 'application/json', 'Content-Encoding': 'gzip', 'X-Orca-Session': sessionId } }).catch(() => {});
  return true;
}
