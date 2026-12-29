import { openingBusy } from '../state/busy';
import { newKey, type ProjectMeta, type ProjectStore, type ProjectCommandStatus, type StoredDocBase } from '../persist/backend';
import { changeForSave, savedVersionBase } from '../projects/versions';
import type { ProjectDraft, ProjectDraftStore } from '../persist/drafts';
import type { StoredDoc } from '../persist/session';
import { clearPlate, emptyPlate, newProject } from '../actions';
import { documentGeneration, leaveDocument, newDocument, snapshot, type Doc } from '../state/history';
import { clearPlateJobs } from '../plater/plates';
import { IDLE_JOB, setState } from '../state/store';
import { project, projectList, flushProject } from './project';
import { writeRoute } from './routes';
import { versionShown, versionView } from './version-view';
import { conflictFailure, failureError, projectFailure, TRASHED, recoveryDocument, type DraftCheckpoint, type CheckpointDocument } from './project-recovery';
export interface RecoveryRuntime {
  storage(): ProjectStore | null; removed: Set<string>;
  checkpoint(): { checkpoint: DraftCheckpoint; durable: Promise<ProjectDraft> };
  hasUnsaved(): boolean; waitForWrites(): Promise<void>;
  beginOpen(): number; openSignal(): AbortSignal; invalidateWrites(): void; isCurrent(mine: number): boolean; adopt(action: () => void): void;
  previous(id: string): void; resetCaptured(): void;
  activeWrite(id: string, gen: number, epoch: number): boolean;
  known: Set<string>;
  refreshList(): void;
  projectSaved(meta: ProjectMeta | undefined): void;
  drafts(): Promise<ProjectDraftStore>;
}
const codec = () => import('../persist/session');
async function documentOffer(document: StoredDoc, projectId: string | null = null): Promise<() => void> {
  const m = await import('./project-slots');
  const offer = await m.documentOffer(document as Parameters<typeof m.documentOffer>[0]);
  return () => m.settleOffer(offer, projectId);
}
export async function keepProjectVersion(runtime: RecoveryRuntime) {
  const id = project.get().context.id, gen = documentGeneration();
  try {
    await runtime.checkpoint().durable;
    await runtime.waitForWrites();
    const rec = await runtime.storage()?.load(id);
    if (id !== project.get().context.id || gen !== documentGeneration()) return;
    if (!rec || runtime.removed.has(id)) throw failureError(projectFailure({ name: 'ProjectDeletedError', message: 'Oops! We couldn\'t find the saved project on the server, but you can save your local draft as a new copy.' }, id, project.get().context.revision));
    project.send({ type: 'REBASE', revision: rec.meta.revision ?? 0 });
    runtime.resetCaptured();
    await flushProject();
  } catch (error) {
    const failure = projectFailure(error, id, project.get().context.revision);
    if (id === project.get().context.id && gen === documentGeneration()) project.send({ type: 'ERROR', error: failure.message, failure });
  }
}
export async function reloadProject(runtime: RecoveryRuntime) {
  const id = project.get().context.id, gen = documentGeneration();
  const receipt = runtime.hasUnsaved() ? runtime.checkpoint() : null;
  await receipt?.durable.catch(() => null);
  if (id !== project.get().context.id || gen !== documentGeneration()) return;
  await openProject(runtime, id, { reload: true });
  const opened = project.get();
  if (opened.context.id === id && (opened.value === 'editing' || opened.value === 'saved') && !opened.context.dirty && receipt) {
    await (await runtime.drafts()).remove(receipt.checkpoint.id, receipt.checkpoint.sequence);
  }
}
export async function openProject(runtime: RecoveryRuntime, id: string, options: { history?: boolean; reload?: boolean } = {}) {
  const cur = project.get();
  if (!options.reload && !versionShown() && cur.context.id === id && (cur.value === 'saved' || cur.value === 'editing' || cur.value === 'saving')) {
    runtime.beginOpen();
    if (options.history !== false) writeRoute(`/p/${encodeURIComponent(id)}`);
    setState({ tab: 'prepare' });
    return;
  }
  if (versionShown()) options = { ...options, reload: true };
  const mine = runtime.beginOpen(), signal = runtime.openSignal();
  if (!options.reload && !project.get().context.loadError) await flushProject();
  else { runtime.invalidateWrites(); await runtime.waitForWrites(); }
  if (!runtime.isCurrent(mine)) return;
  runtime.invalidateWrites();
  runtime.previous(project.get().context.id);
  runtime.resetCaptured();
  project.send({ type: 'OPEN', id });
  versionView.send({ type: 'LATEST' });
  setState({ tab: 'prepare' });
  const busy = openingBusy.begin('Opening');
  if (options.history !== false) writeRoute(`/p/${encodeURIComponent(id)}`);
  const missing = () => {
    runtime.adopt(() => { leaveDocument(); clearPlate(); newDocument(true); });
    project.send({ type: 'MISSING', id });
  };
  try {
    const store = runtime.storage();
    if (!store) throw new Error('Oops! Project storage isn\'t available right now.');
    const rec = await store.load(id, signal);
    if (!runtime.isCurrent(mine)) return;
    if (!rec || runtime.removed.has(rec.meta.id)) return missing();
    if (rec.meta.id !== id) writeRoute(`/p/${encodeURIComponent(rec.meta.id)}`, true);
    const document = recoveryDocument(rec.doc) as StoredDoc;
    const offered = documentOffer(document, rec.meta.id);
    const fields = await (await codec()).decode(document, (k) => store.getBlob(rec.meta.id, k, signal));
    const settleOffer = await offered;
    if (!runtime.isCurrent(mine)) return;
    if (runtime.removed.has(rec.meta.id)) return missing();
    for (const k of Object.keys(rec.doc.files ?? {})) runtime.known.add(`${rec.meta.id}/${k}`);
    runtime.adopt(() => {
      leaveDocument(); clearPlateJobs();
      setState({ ...emptyPlate(), ...fields, projectName: rec.meta.name, tab: 'prepare', job: IDLE_JOB });
      newDocument(true);
      settleOffer();
    });
    savedVersionBase(rec.meta.id, snapshot());
    project.send({ type: 'OPENED', meta: rec.meta });
  } catch (error) {
    if (!runtime.isCurrent(mine)) return;
    if ((error as { status?: number })?.status === 410) return missing();
    runtime.adopt(() => { leaveDocument(); clearPlate(); newDocument(true); });
    const failure = projectFailure(error, id, project.get().context.revision, true);
    project.send({ type: 'ERROR', error: failure.message, failure });
  } finally {
    busy.end();
  }
}
export async function viewProjectVersion(runtime: RecoveryRuntime, id: string, record: { meta: ProjectMeta; doc: StoredDocBase }, enter: () => boolean) {
  const mine = runtime.beginOpen();
  await flushProject();
  if (!runtime.isCurrent(mine) || project.get().context.id !== id) return false;
  const document = recoveryDocument(record.doc) as StoredDoc;
  if (!runtime.isCurrent(mine)) return false;
  const offered = documentOffer(document, id);
  const fields = await (await codec()).decode(document, (k) => runtime.storage()!.getBlob(id, k));
  const settleOffer = await offered;
  if (!runtime.isCurrent(mine)) return false;
  if (!enter()) return false;
  runtime.invalidateWrites();
  runtime.adopt(() => {
    leaveDocument(); clearPlateJobs();
    setState({ ...fields, projectName: record.meta.name, gizmo: 'none', dialog: null, job: IDLE_JOB });
    newDocument(true);
    settleOffer();
  });
  return true;
}
export async function copyProjectVersion(runtime: RecoveryRuntime, id: string, record: { doc: StoredDocBase }, name: string) {
  const document = recoveryDocument(record.doc) as StoredDoc, offered = documentOffer(document);
  const fields = await (await codec()).decode(document, (k) => runtime.storage()!.getBlob(id, k));
  const settleOffer = await offered;
  if (!await newProject()) return false;
  setState({ ...fields, projectName: name, tab: 'prepare', gizmo: 'none', dialog: null, job: IDLE_JOB });
  settleOffer();
  return true;
}
export async function renameProject(runtime: RecoveryRuntime, id: string, name: string) {
  if (!name.trim()) return;
  const storage = runtime.storage();
  if (!storage) throw new Error('Oops! Project storage isn\'t available right now.');
  const current = id === project.get().context.id, gen = documentGeneration();
  let resumed = false;
  for (const pending of storage.commands()) if (pending.id === id && pending.kind === 'rename' && pending.name !== undefined) {
    await storage.rename(id, pending.name); resumed ||= pending.name === name.trim();
  }
  if (current) {
    if (id === project.get().context.id && gen === documentGeneration()) setState({ projectName: name.trim() });
    return;
  }
  if (resumed) { runtime.refreshList(); return; }
  await runtime.waitForWrites();
  await storage.rename(id, name.trim()); runtime.refreshList();
}
interface PendingAction<T> { run(): Promise<T>; matches(command: Readonly<ProjectCommandStatus>): boolean; task: Promise<T> | null }
const duplicateIntents = new WeakMap<RecoveryRuntime, Map<string, PendingAction<ProjectMeta>>>();
const deleteIntents = new WeakMap<RecoveryRuntime, Map<string, PendingAction<() => Promise<void>>>>();
const removalOwners = new WeakMap<RecoveryRuntime, Map<string, { revision: number | null; dismissedRestore: boolean }>>();
function actionMap<T>(owners: WeakMap<RecoveryRuntime, Map<string, PendingAction<T>>>, runtime: RecoveryRuntime) {
  let map = owners.get(runtime);
  if (!map) { map = new Map(); owners.set(runtime, map); }
  return map;
}
function attemptAction<T>(map: Map<string, PendingAction<T>>, id: string, create: () => Omit<PendingAction<T>, 'task'>): Promise<T> {
  let intent = map.get(id);
  if (!intent) { intent = { ...create(), task: null }; map.set(id, intent); }
  if (!intent.task) {
    const retained = intent, task = Promise.resolve().then(retained.run);
    retained.task = task;
    void task.then(() => { if (map.get(id) === retained) map.delete(id); }, () => {}).finally(() => {
      if (retained.task === task) retained.task = null;
    });
  }
  return intent.task!;
}
export function discardRejectedProjectCommand(runtime: RecoveryRuntime, operationId: string): void {
  const storage = runtime.storage();
  if (!storage) throw new Error('Oops! Project storage isn\'t available right now.');
  const command = storage.commands().find((entry) => entry.operationId === operationId);
  if (!command || command.state !== 'conflict') throw new Error('Wait until the save conflict finishes resolving before dismissing this notice.');
  const map = command.kind === 'duplicate' ? duplicateIntents.get(runtime) : command.kind === 'archive' ? deleteIntents.get(runtime) : undefined;
  const action = map?.get(command.id), matching = action?.matches(command);
  if (matching && action?.task) throw new Error('Hang tight—waiting for the last action to finish before dismissing.');
  storage.discardRejectedCommand(operationId);
  if (matching && map && map.get(command.id) === action) map.delete(command.id);
  const owner = removalOwners.get(runtime)?.get(command.id);
  if (command.kind === 'restore' && owner?.revision === command.expectedRevision) owner.dismissedRestore = true;
}
export async function duplicateProject(runtime: RecoveryRuntime, id: string): Promise<ProjectMeta | null> {
  const store = runtime.storage();
  if (!store) return null;
  return attemptAction(actionMap(duplicateIntents, runtime), id, () => {
    const newId = newKey(), name = `${projectList()?.find((p) => p.id === id)?.name ?? project.get().context.name} copy`;
    const current = id === project.get().context.id, gen = documentGeneration();
    let prepared = false, meta: ProjectMeta | null = null;
    return { matches: (command) => command.kind === 'duplicate' && command.newId === newId && command.name === name, run: async () => {
      if (!prepared) {
        if (current && id === project.get().context.id && gen === documentGeneration()) await flushProject();
        await runtime.waitForWrites(); prepared = true;
      }
      meta ??= await store.duplicate(id, newId, name);
      runtime.refreshList(); return meta;
    } };
  });
}
export async function deleteProject(runtime: RecoveryRuntime, id: string): Promise<() => Promise<void>> {
  const storage = runtime.storage();
  if (!storage) throw new Error('Oops! Project storage isn\'t available right now.');
  return attemptAction(actionMap(deleteIntents, runtime), id, () => {
    const gen = documentGeneration(), current = id === project.get().context.id, owner = { revision: null as number | null, dismissedRestore: false };
    let owners = removalOwners.get(runtime);
    if (!owners) { owners = new Map(); removalOwners.set(runtime, owners); }
    const retainedOwners = owners;
    let ack: Awaited<ReturnType<ProjectStore['remove']>> | null = null, restored = false, restoring: Promise<void> | null = null;
    const undo = () => {
      if (owner.dismissedRestore) return Promise.reject(new Error('That undo couldn\'t be applied and was dismissed. Check your project before restoring an older version.'));
      if (restored) return Promise.resolve();
      if (!restoring) {
        const task = Promise.resolve().then(async () => {
          if (retainedOwners.get(id) !== owner) throw new Error('This project was deleted more recently—use the latest Undo button to bring it back.');
          await storage.restore(id, ack!.revision);
          restored = true;
          if (retainedOwners.get(id) === owner) { retainedOwners.delete(id); runtime.removed.delete(id); }
          runtime.refreshList();
        });
        restoring = task;
        void task.finally(() => { if (restoring === task) restoring = null; }).catch(() => {});
      }
      return restoring;
    };
    return { matches: (command) => command.kind === 'archive', run: async () => {
      if (!ack) { await runtime.waitForWrites(); ack = await storage.remove(id); }
      owner.revision = ack.revision; retainedOwners.set(id, owner); runtime.removed.add(id);
      if (current && id === project.get().context.id && gen === documentGeneration()) {
        runtime.invalidateWrites(); runtime.beginOpen(); project.send({ type: 'DELETED' });
        runtime.adopt(() => { leaveDocument(); clearPlate(); newDocument(true); });
        setState({ tab: 'prepare' }); writeRoute('/');
      }
      runtime.refreshList(); return undo;
    } };
  });
}

export async function restoreArchivedProject(runtime: RecoveryRuntime, id: string, expectedRevision?: number) {
  const storage = runtime.storage();
  if (!storage) throw new Error('Oops! Project storage isn\'t available right now.');
  const owner = removalOwners.get(runtime)?.get(id), removed = runtime.removed.has(id);
  const ack = await storage.restore(id, expectedRevision);
  if (removed && removalOwners.get(runtime)?.get(id) === owner) { removalOwners.get(runtime)?.delete(id); runtime.removed.delete(id); }
  runtime.refreshList();
  return ack;
}

const trashed = (id: string, revision: number) => failureError(projectFailure({ name: 'ProjectDeletedError', message: TRASHED }, id, revision));

export async function saveProjectSnapshot(runtime: RecoveryRuntime, capture: {
  id: string; document: Doc; gen: number; version: number; revision: number; storage: ProjectStore | null;
  receipt: { checkpoint: DraftCheckpoint; durable: Promise<ProjectDraft> };
}) {
  const { id, document, gen, version, revision, storage, receipt } = capture;
    let drafted = false;
    const draftSettled = receipt.durable.then(() => { drafted = true; }, () => { drafted = true; });
    if (revision > 0) await draftSettled;
    if (!storage) throw new Error('Oops! Project storage isn\'t available right now.');
    if (runtime.removed.has(id)) { if (runtime.activeWrite(id, gen, version)) throw trashed(id, revision); return; }
    if (runtime.activeWrite(id, gen, version) && project.get().value === 'conflict') throw failureError(project.get().context.failure ?? conflictFailure(id, revision));
    const { encode, nameOf, plateCount, thumbnail } = await codec();
    const { stored, blobs } = await encode(document);
    for (const [k, b] of blobs) {
      if (runtime.known.has(`${id}/${k}`)) continue;
      await storage.putBlob(id, k, b);
      runtime.known.add(`${id}/${k}`);
    }
    if (runtime.removed.has(id)) { if (runtime.activeWrite(id, gen, version)) throw trashed(id, revision); return; }
    const meta = { name: nameOf(document), savedAt: Date.now(), objects: plateCount(document), revision, change: changeForSave(id, document, revision) };
    const committed: CheckpointDocument = { ...stored, recoveryCheckpoint: receipt.checkpoint };
    const retireDraft = drafted ? receipt.checkpoint : undefined;
    const { project: listedMeta, ...acknowledgement } = await storage.save(id, meta, committed, meta.objects === 0 ? null : runtime.activeWrite(id, gen, version) ? await thumbnail() ?? undefined : undefined, retireDraft);
    savedVersionBase(id, document);
    if (runtime.activeWrite(id, gen, version)) project.send({ type: 'SAVED', id, ...meta, ...acknowledgement, checkpoint: receipt.checkpoint });
    if (!runtime.activeWrite(id, gen, version) || project.get().value !== 'conflict') {
      if (!retireDraft || !listedMeta) {
        await draftSettled;
        await runtime.drafts().then((drafts) => drafts.remove(receipt.checkpoint.id, receipt.checkpoint.sequence)).catch(() => {});
      }
    }
    runtime.projectSaved(listedMeta);
}
