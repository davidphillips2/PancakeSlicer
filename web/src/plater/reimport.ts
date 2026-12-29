import { Matrix4, Vector2, Vector3 } from 'three';
import { importFiles } from '../actions';
import { blobDigest } from '../api/blobs';
import type { StepImportOptions } from '../components/StepImportDialog';
import { importing } from '../flow/import';
import { getState, type PlateObject, type State } from '../state/store';
import { instanceBox, nearestFreeSpot } from './geometry';
import { carryPaint } from './paint';

export interface DiskLink { entry: FileSystemFileEntry; stamp: string; seen?: string; step?: StepImportOptions | null }

const links = new WeakMap<File, DiskLink>();
const stampOf = (f: File) => `${f.lastModified}:${f.size}`;
let timer = 0, looking = false;

export function follow(file: File, entry: FileSystemFileEntry) {
  links.set(file, { entry, stamp: stampOf(file) });
  timer ||= window.setInterval(() => void look(), 1000);
}

export function followAs(file: File, source: File, step?: StepImportOptions | null) {
  const link = links.get(file);
  if (link) links.set(source, Object.assign(link, { step }));
}

const everyObject = (s: State) => [...s.objects, ...s.projectPlates.filter((p) => p.index !== s.plateIndex).flatMap((p) => p.objects)].filter((o) => !o.project && !o.native);

async function look() {
  const s = getState();
  if (looking || document.hidden || document.querySelector('dialog[open]') || s.loading || s.gizmo !== 'none' || importing.machine.get().value === 'running') return;
  looking = true;
  try {
    for (const link of new Set(everyObject(s).flatMap((o) => links.get(o.source) ?? []))) {
      const file = await new Promise<File | null>((done) => link.entry.file(done, () => done(null)));
      if (!file || stampOf(file) === link.stamp) continue;
      const seen = link.seen;
      link.seen = stampOf(file);
      if (seen !== link.seen && Date.now() - file.lastModified < 2000) continue;
      link.stamp = link.seen;
      links.set(file, link);
      await importFiles([file], { link });
    }
  } finally {
    looking = false;
  }
}

const stem = (o: PlateObject) => o.source.name.replace(/\.[^.]+$/, '').replace(/\s*\(\d+\)$/, '').toLowerCase();

function alike(a: PlateObject, b: PlateObject) {
  const size = (o: PlateObject) => instanceBox({ ...o, rotX: 0, rotY: 0, scale: [1, 1, 1] }, { ...o.instances[0], rotZ: 0 }).getSize(new Vector3()).toArray();
  const p = size(a), q = size(b);
  return p.every((v, k) => Math.max(v, q[k]) <= 2 * Math.min(v, q[k]));
}

export async function newVersions(added: PlateObject[], link?: DiskLink): Promise<Map<PlateObject, Set<File>>> {
  const versions = new Map<PlateObject, Set<File>>(), here = everyObject(getState());
  for (const n of added) {
    if (added.some((o) => o !== n && stem(o) === stem(n))) continue;
    const old = here.filter((o) => link ? links.get(o.source) === link : stem(o) === stem(n) && alike(o, n));
    const sums = new Map(await Promise.all(old.map(async (o) => [o, await blobDigest(o.source)] as const)));
    if ([...sums.values()].includes(await blobDigest(n.source))) continue;
    const same = new Set(sums.values()).size > 1 ? old.filter((o) => o.source.name === n.source.name) : old;
    if (new Set(same.map((o) => sums.get(o))).size === 1) versions.set(n, new Set(same.map((o) => o.source)));
  }
  return versions;
}

function swap(o: PlateObject, n: PlateObject): PlateObject {
  const centre = (x: PlateObject) => new Vector3(...(x.geometry.userData.sourceCentre as [number, number, number] ?? [0, 0, 0]));
  const back = centre(o).sub(centre(n)), move = new Matrix4().makeTranslation(...back.toArray()), undo = move.clone().invert();
  const parts = n.volumes?.map((v) => {
    const was = o.volumes?.find((x) => x.type === 'part' && x.name === v.name);
    return was ? { ...v, extruder: was.extruder, settings: was.settings,
      paint: carryPaint(was, v.geometry, new Matrix4().fromArray(was.matrix).invert().multiply(undo).multiply(new Matrix4().fromArray(v.matrix))) } : v;
  }) ?? [];
  const own = o.volumes?.filter((v) => !n.volumes || v.type !== 'part' || v.text || v.svg)
    .map((v) => ({ ...v, matrix: move.clone().multiply(new Matrix4().fromArray(v.matrix)).elements })) ?? [];
  const height = (x: PlateObject) => x.geometry.boundingBox!.max.z;
  return { ...o, geometry: n.geometry, source: n.source, simplification: n.simplification, paint: carryPaint(o, n.geometry, undo),
    layerProfile: Math.abs(height(o) - height(n)) < 1e-3 ? o.layerProfile : undefined,
    brimEars: o.brimEars?.map((e) => ({ ...e, p: new Vector3(...e.p).add(back).toArray() })),
    volumes: parts.length + own.length ? [...parts, ...own] : undefined };
}

export function putVersions(s: State, versions: Map<PlateObject, Set<File>>, area: Parameters<typeof nearestFreeSpot>[3]): Pick<State, 'objects' | 'projectPlates'> {
  const update = (list: PlateObject[]) => {
    let next = list.map((o) => {
      const n = [...versions].find(([, old]) => old.has(o.source))?.[0];
      return n ? swap(o, n) : o;
    });
    const hits = (all: PlateObject[], id: number) => {
      const boxes = all.flatMap((o) => o.instances.map((i) => ({ id: i.id, box: instanceBox(o, i) }))), mine = boxes.find((b) => b.id === id)!.box;
      return boxes.some((b) => b.id !== id && b.box.intersectsBox(mine));
    };
    for (const [k, o] of list.entries()) for (const i of next[k] === o ? [] : o.instances) {
      if (!hits(next, i.id) || hits(list, i.id)) continue;
      const box = instanceBox(next[k], i), size = box.getSize(new Vector3()), at = box.getCenter(new Vector3());
      const spot = nearestFreeSpot(next.map((x) => ({ ...x, instances: x.instances.filter((j) => j.id !== i.id) })), new Vector2(size.x + 4, size.y + 4), new Vector2(at.x, at.y), area);
      if (spot) next = next.map((x, m) => m === k ? { ...x, instances: x.instances.map((j) => j.id === i.id ? { ...j, x: j.x + spot.x - at.x, y: j.y + spot.y - at.y } : j) } : x);
    }
    return next;
  };
  return { objects: update(s.objects), projectPlates: s.projectPlates.map((p) => ({ ...p, objects: update(p.objects) })) };
}
