import { onLiveEvent } from '../live-events';
import type { ProjectMeta, ProjectStore, StoredDocBase } from '../persist/backend';
import type { StoredDoc } from '../persist/session';
import { savedDocument, savedVersionBase } from '../projects/versions';
import { sameContents, snapshot, stepOpen, undoable, type Doc } from '../state/history';
import { newId, reserveIds, setState, type State } from '../state/store';
import { importing } from './import';
import { project } from './project';
import { mergeDocuments, onPlate, sameDocument } from './project-merge';
import { recoveryDocument } from './project-recovery';
import { tools } from './tools';
import { versionShown } from './version-view';

export interface AgentEdit { project: string; revision: number; meta: ProjectMeta }
export interface AgentEditRuntime {
  storage(): ProjectStore | null; known: Set<string>;
  adopt(action: () => void): void;
  shown(id: string, meta: ProjectMeta, dirty: boolean): Promise<void>;
  edited(edit: AgentEdit): void;
}

const pause = (ms: number) => new Promise<void>((resolve) => { setTimeout(resolve, ms); });
const inHand = () => tools.get().value === 'dragging' || stepOpen() || importing.machine.get().value === 'running';
const codec = () => import('../persist/session');
const named = (doc: StoredDocBase, meta: ProjectMeta) => ({ ...recoveryDocument(doc), projectName: meta.name }) as StoredDoc;
const highestId = (doc: StoredDoc) => Math.max(0, ...[...doc.objects, ...doc.projectPlates.flatMap((p) => p.objects)]
  .flatMap((o) => [o.id, ...o.instances.map((i) => i.id), ...(o.volumes ?? []).map((v) => v.id)]));

export async function showAgentEdit(runtime: AgentEditRuntime, id: string): Promise<boolean> {
  const here = () => project.get().context.id === id && !versionShown() && project.get().value !== 'opening';
  const { encode, decode } = await codec();
  let record: Awaited<ReturnType<ProjectStore['load']>> = null;
  while (here()) {
    if (inHand() || project.get().value === 'saving') { await pause(100); continue; }
    record ??= await runtime.storage()?.load(id) ?? null;
    if (!record) return false;
    const { meta, doc } = record;
    if ((meta.revision ?? 0) <= project.get().context.revision) return true;
    const base = savedDocument(id), mine = snapshot();
    if (!base) return false;
    const [from, own] = await Promise.all([encode(base), encode(mine)]), theirs = named(doc, meta);
    reserveIds(highestId(theirs));
    const dirty = !sameDocument(own.stored, from.stored);
    const target = dirty ? mergeDocuments(from.stored, own.stored, theirs, newId) : onPlate(theirs, mine.plateIndex);
    const live = { doc: mine, stored: own.stored }, asset = (key: string) => runtime.storage()!.getBlob(id, key);
    const fields = await decode(target, asset, live), saved = dirty ? await decode(theirs, asset, live) : null;
    if (!here()) return true;
    if (inHand() || project.get().value === 'saving' || !sameContents(mine, snapshot())) continue;
    for (const key of Object.keys(doc.files ?? {})) runtime.known.add(`${id}/${key}`);
    runtime.adopt(() => undoable('Agent changes', () => setState(shown(fields))));
    savedVersionBase(id, saved ? { ...snapshot(), ...shown(saved), selected: null } as Doc : snapshot());
    await runtime.shown(id, meta, dirty);
    return true;
  }
  return true;
}
function shown(fields: Partial<State>): Partial<State> {
  const { selected: _selected, projectSlots: _slots, ...rest } = fields;
  return rest;
}

export function followAgentEdits(runtime: AgentEditRuntime) {
  onLiveEvent('project', (data) => runtime.edited(JSON.parse(data) as AgentEdit));
}
