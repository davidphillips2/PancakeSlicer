import type { StoredDoc } from '../persist/session';

type Fields = Record<string, unknown>;
type Item = Fields & { id: number };
type Plate = StoredDoc['projectPlates'][number] & { events?: StoredDoc['events'] };
type Shape = Omit<StoredDoc, 'objects' | 'events' | 'projectPlates' | 'plateIndex' | 'selected' | 'files' | 'profileSnapshots'> & { plates: Plate[] };

const isFields = (v: unknown): v is Fields => !!v && typeof v === 'object' && [Object.prototype, null].includes(Object.getPrototypeOf(v));
const isItems = (v: unknown): v is Item[] => Array.isArray(v) && v.every((x) => isFields(x) && typeof x.id === 'number');

export function sameData(a: unknown, b: unknown): boolean {
  if (a === b) return true;
  if (!a || !b || typeof a !== 'object' || typeof b !== 'object') return false;
  if (Array.isArray(a) && Array.isArray(b) || ArrayBuffer.isView(a) && ArrayBuffer.isView(b) && a.constructor === b.constructor) {
    const x = a as ArrayLike<unknown>, y = b as ArrayLike<unknown>;
    if (x.length !== y.length) return false;
    for (let i = 0; i < x.length; i++) if (x[i] !== y[i] && !sameData(x[i], y[i])) return false;
    return true;
  }
  if (a instanceof Map && b instanceof Map) return sameData([...a], [...b]);
  if (!isFields(a) || !isFields(b)) return false;
  return Object.keys(a).every((k) => sameData(a[k], b[k])) && Object.keys(b).every((k) => k in a || b[k] === undefined);
}

function mergeItems(base: Item[], mine: Item[], theirs: Item[], fresh: (item: Item) => Item): Item[] {
  const before = new Map(base.map((x) => [x.id, x])), ours = new Map(mine.map((x) => [x.id, x])), other = new Set(theirs.map((x) => x.id));
  const out: Item[] = [], added: Item[] = [];
  for (const item of theirs) {
    const old = before.get(item.id), own = ours.get(item.id);
    if (!old && own && !sameData(item, own)) added.push(fresh(item));
    else if (!own) { if (!old || !sameData(old, item)) out.push(item); }
    else out.push(mergeValue(old, own, item, fresh) as Item);
  }
  for (const item of mine) {
    const old = before.get(item.id);
    if (!other.has(item.id) ? !old || !sameData(old, item) : !old && !out.some((x) => x.id === item.id)) out.push(item);
  }
  return [...out, ...added];
}

function mergeValue(base: unknown, mine: unknown, theirs: unknown, fresh: (item: Item) => Item): unknown {
  if (sameData(mine, base)) return theirs;
  if (sameData(theirs, base) || sameData(mine, theirs)) return mine;
  if (isItems(mine) && isItems(theirs) && (isItems(base) || base === undefined)) return mergeItems(base ?? [], mine, theirs, fresh);
  if (!isFields(mine) || !isFields(theirs)) return mine;
  const old = isFields(base) ? base : {}, out: Fields = {};
  for (const key of new Set([...Object.keys(theirs), ...Object.keys(mine)])) {
    const value = mergeValue(old[key], mine[key], theirs[key], fresh);
    if (value !== undefined) out[key] = value;
  }
  return out;
}

function shapeOf(doc: StoredDoc): Shape {
  const { objects, events, projectPlates, plateIndex, selected: _selected, files: _files, profileSnapshots: _snapshots, ...rest } = doc;
  const plates = projectPlates.length ? projectPlates.map((p) => p.index === plateIndex ? { ...p, objects, events } : p)
    : [{ index: 1, name: '', origin: [0, 0], settings: {}, objects, events } as Plate];
  return { ...rest, plates };
}

export const sameDocument = (a: StoredDoc, b: StoredDoc) => sameData(shapeOf(a), shapeOf(b));

export function onPlate(doc: StoredDoc, plateIndex: number): StoredDoc {
  if (doc.plateIndex === plateIndex || !doc.projectPlates.some((p) => p.index === plateIndex)) return doc;
  const { plates } = shapeOf(doc), plate = plates.find((p) => p.index === plateIndex)!;
  return { ...doc, projectPlates: plates, plateIndex, objects: plate.objects, events: plate.events ?? [], selected: null };
}

const list = (v: unknown) => (isItems(v) ? v : []);
const objectsOf = (plates: readonly Item[]) => plates.flatMap((p) => list(p.objects));

function usedFiles(files: Record<string, string>, plates: Plate[], project: string | null): Record<string, string> {
  const used = new Set<string>(plates.flatMap((p) => p.objects.flatMap((o) => [o.source, ...Object.values(o.native?.files ?? {})])));
  if (project) used.add(project);
  return Object.fromEntries(Object.entries(files).filter(([key]) => used.has(key)));
}

export function mergeDocuments(base: StoredDoc, mine: StoredDoc, theirs: StoredDoc, newId: () => number): StoredDoc {
  const renumber = (v: unknown) => list(v).map((x) => ({ ...x, id: newId() }));
  const fresh = (item: Item): Item => ({ ...item, id: newId(), ...(item.instances ? { instances: renumber(item.instances) } : {}), ...(item.volumes ? { volumes: renumber(item.volumes) } : {}) });
  const split = (doc: StoredDoc) => {
    const { plates, ...rest } = shapeOf(doc);
    return { rest, plates: plates.map(({ index, ...p }) => ({ ...p, id: index }) as unknown as Item) };
  };
  const from = split(base), own = split(mine), other = split(theirs);
  const known = new Set(objectsOf(from.plates).map((o) => o.id)), ours = new Map(objectsOf(own.plates).map((o) => [o.id, o]));
  const yours = other.plates.map((p): Item => ({ ...p, objects: list(p.objects).map((o) => known.has(o.id) || !ours.has(o.id) || sameData(o, ours.get(o.id)) ? o : fresh(o)) }));
  let spare = 1e6;
  const merged = mergeItems(from.plates, own.plates, yours, (p) => ({ ...p, id: spare++, objects: list(p.objects).map(fresh) })).sort((a, b) => a.id - b.id);
  const home = new Map(own.plates.flatMap((p) => list(p.objects).map((o) => [o.id, p.id] as const)));
  const placed = new Set(merged.flatMap((p) => list(p.objects).filter((o) => home.get(o.id) === p.id).map((o) => o.id)));
  const taken = new Set<number>();
  const claim = (x: Item): Item => { const id = taken.has(x.id) ? newId() : x.id; taken.add(id); return id === x.id ? x : { ...x, id }; };
  const plates = merged.map(({ id, ...p }, i) => ({ ...p, index: i + 1,
    objects: list(p.objects).filter((o) => !placed.has(o.id) || home.get(o.id) === id).map((o) => ({ ...claim(o),
      ...(o.instances ? { instances: list(o.instances).map(claim) } : {}), ...(o.volumes ? { volumes: list(o.volumes).map(claim) } : {}) })) }) as unknown as Plate);
  const active = plates[Math.max(0, merged.findIndex((p) => p.id === mine.plateIndex))];
  const rest = mergeValue(from.rest, own.rest, other.rest, fresh) as typeof own.rest;
  return { ...rest, profileSnapshots: (rest.printer === mine.printer ? mine : theirs).profileSnapshots, files: usedFiles({ ...theirs.files, ...mine.files }, plates, rest.project), selected: null,
    plateIndex: active.index, objects: active.objects, events: active.events ?? [],
    projectPlates: plates.length > 1 || mine.projectPlates.length || theirs.projectPlates.length ? plates : [] } as StoredDoc;
}
