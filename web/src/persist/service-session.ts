import { appUrl } from '../app-url';
import { createServiceDocument } from './service-document';
import { requireWorkspaceService } from './service';
type Notices = Record<string, { at?: number; dismissed?: boolean }>;
const notices = (remote: unknown, local: unknown) => {
  const all: Notices = { ...(remote as Notices ?? {}) };
  for (const [id, n] of Object.entries(local as Notices ?? {})) if ((n?.at ?? 0) >= (all[id]?.at ?? 0)) all[id] = n;
  return Object.fromEntries(Object.entries(all).sort(([, a], [, b]) => (b?.at ?? 0) - (a?.at ?? 0)).slice(0, 24));
};
export type SessionDocument = { projectSlotNotices?: Notices };
const session = createServiceDocument<SessionDocument>(appUrl('/api/session'), 'PATCH', 'session', requireWorkspaceService,
  { projectSlotNotices: notices }, ({ blankSetup: _, fsmRecovery: _recovery, ...rest }: SessionDocument & Record<string, unknown>) => rest);
export const serviceSessionSnapshot = session.snapshot;
export const subscribeServiceSession = session.subscribe;
export const sessionDocument = () => session.snapshot().document;
export const loadServiceSession = session.hydrate;
export function patchServiceSession(document: SessionDocument): void { session.patch(structuredClone(document)); }
export const retryServiceSession = () => session.flush(true);
export const serviceSessionUnreachable = () => session.machine.get().context.transient;
