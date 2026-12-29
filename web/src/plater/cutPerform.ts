import { beginBusy } from '../state/busy';
import * as THREE from 'three';
import { bedArea } from '../actions';
import { responseError } from '../api/access';
import { appendLibrary, plateSignature } from '../slice-input';
import { beginStep, undoable } from '../state/history';
import { effectiveConfig, getState, newId, setState, toast, type Instance, type PlateObject, type State, type Volume, type VolumeType } from '../state/store';
import { projectBlob } from '../saveProject';
import { bakeStl, centred, instanceBox, instanceMatrix, loadMesh, loadProject, nearestFreeSpot, objectMatrix } from './geometry';
import { canPerformCut, cutNormal, cutPoint, cutTarget, initialCut } from './cut';
import { archivePainting, paintJson } from './paint';
import type { ProjectItem } from './threemf';
import { attachFiles, postJob, type SliceInput } from '../api/blobs';

interface Piece { side: 'upper' | 'lower' | `dowel-${number}`; triangles: number; open_edges: number; volume_mm3: number; frame?: number[] }
export interface Leaf { geometry: THREE.BufferGeometry; world: THREE.Matrix4; name: string; type: VolumeType; paint?: PlateObject['paint']; from?: Volume }
interface Cutting { side: Piece['side']; name: string; frame: THREE.Matrix4; leaves: Leaf[]; file?: File }

const PART = 'cut-part-';
const baseName = (o: PlateObject) => o.name.replace(/\.(stl|obj)$/i, '');
const keepsParts = (o: PlateObject) => !!o.volumes?.length || !!paintJson(o);
const withPaint = (o: PlateObject): PlateObject => o.paint || !o.project?.paint ? o : { ...o, paint: archivePainting(o.project.paint) ?? undefined };

function cutProject(s: State, o: PlateObject): Promise<Blob> {
  const object: PlateObject = { ...o, project: undefined, native: undefined, brimEars: undefined, layerProfile: undefined, ranges: undefined,
    volumes: o.volumes?.map((v, k) => ({ ...v, name: `${PART}${k}` })), instances: [{ id: o.instances[0].id, x: 0, y: 0, z: 0, rotZ: 0 }] };
  return projectBlob({ ...s, project: null, projectPlates: [], events: [], objects: [object] });
}

async function projectLeaves(file: File, o: PlateObject): Promise<Leaf[][]> {
  const pieces = new Map<number, Leaf[]>();
  let items: ProjectItem[] = [];
  await loadProject(file, {
    items(list) { items = list; },
    mesh(i, geometry, centre) {
      const item = items[i], name = (item.part ? item.name : item.partName) ?? '';
      const from = name.startsWith(PART) ? o.volumes?.[Number(name.slice(PART.length))] : undefined;
      const leaf: Leaf = { geometry, world: new THREE.Matrix4().makeTranslation(centre.x, centre.y, centre.z), name: from?.name ?? name, type: item.part?.type ?? 'part',
        paint: item.paint ? archivePainting(item.paint) ?? undefined : undefined, from };
      const parent = item.part?.parent ?? i;
      pieces.set(parent, [...pieces.get(parent) ?? [], leaf]);
    },
    missing() {},
  }, true);
  return [...pieces].sort(([a], [b]) => a - b).map(([, leaves]) => leaves);
}

export async function pieceObject(s: State, o: PlateObject, name: string, leaves: Leaf[], file?: File): Promise<PlateObject> {
  const [main, ...rest] = leaves, own = main.from, back = main.world.clone().invert();
  const process = effectiveConfig(s, 'process');
  const outer = Object.fromEntries(Object.keys(own?.settings ?? {}).map((k) => [k, o.settings[k] ?? process[k]]).filter(([, v]) => v !== undefined));
  const volumes = rest.map(({ geometry, world, name, type, paint, from }): Volume => {
    const [mesh, centre] = centred(geometry), solid = type === 'part';
    return { ...from, id: newId(), name, type, geometry: mesh, matrix: back.clone().multiply(world).multiply(centre).elements, native: undefined, text: undefined, svg: undefined, paint,
      extruder: from?.extruder || (solid && own?.extruder ? o.extruder : 0), settings: { ...(solid ? outer : {}), ...from?.settings } };
  });
  const piece: PlateObject = { ...o, id: newId(), name, geometry: main.geometry, source: file ?? new File([], ''), rotX: 0, rotY: 0, scale: [1, 1, 1], extruder: own?.extruder || o.extruder,
    settings: { ...o.settings, ...own?.settings }, volumes: volumes.length ? volumes : undefined, paint: main.paint, instances: [],
    project: undefined, native: undefined, simplification: undefined, brimEars: undefined, layerProfile: undefined, text: undefined, svg: undefined };
  if (!file) piece.source = new File([await bakeStl(piece)], `${name}.stl`, { type: 'model/stl' });
  return piece;
}

export function pieceInstance(o: PlateObject, i: Instance, piece: PlateObject, world: THREE.Matrix4): Instance {
  const moved: Instance = { ...i, id: newId(), native: undefined, x: 0, y: 0, z: 0 };
  const from = new THREE.Vector3().applyMatrix4(instanceMatrix(piece, moved));
  const to = new THREE.Vector3().applyMatrix4(instanceMatrix(o, i).multiply(objectMatrix(o).invert()).multiply(world));
  moved.x = to.x - from.x;
  moved.y = to.y - from.y;
  moved.z = -instanceBox(piece, moved).min.z;
  return moved;
}

let busy = false;

export async function performCut() {
  const s = getState();
  const t = cutTarget(s);
  const c = s.cut;
  if (busy || !t || !c || !s.api || s.api.mock || !canPerformCut(s)) return;
  const o = withPaint(t.o), { inst } = t;
  busy = true;
  const signature = plateSignature(s);
  const loaded: THREE.BufferGeometry[] = [], overlay = beginBusy('Cutting object');
  try {
    setState({ toast: null });
    const toStl = instanceMatrix(o, inst).multiply(objectMatrix(o).invert()).invert();
    const p = cutPoint(s, c)!.applyMatrix4(toStl);
    const n = cutNormal(c).transformDirection(toStl);
    if (n.z < -1 + 1e-9) n.set(1e-5, 0, -1).normalize();
    const joints = c.mode === 'dovetail' || c.connectors?.length ? await import('./cutJoints') : null;
    const fd = {} as SliceInput;
    fd.operation = 'cut';
    fd.cut = [p.x, p.y, p.z, n.x, n.y, n.z].map((v) => v.toFixed(6)).join(',');
    fd.cut_keep = c.toParts || c.keepUpper && c.keepLower ? 'both' : c.keepUpper ? 'upper' : 'lower';
    if (c.placeLower && !c.toParts) fd.cut_place_lower = true;
    for (const [k, v] of Object.entries(joints?.jointFields(s, c, toStl, p, n) ?? {})) fd[k] = v;
    const parts = keepsParts(o);
    if (parts) fd.output = '3mf';
    await attachFiles(fd, [parts ? { name: 'cut.3mf', blob: await cutProject(s, o) } : { name: 'cut.stl', blob: await bakeStl(o) }]);
    appendLibrary(fd, s);
    const response = await postJob(fd);
    if (!response.ok) throw await responseError(response);
    const { id } = await response.json() as { id: string };
    let pieces: Piece[], cuts: Cutting[];
    try {
      pieces = await new Promise<Piece[]>((resolve, reject) => {
        const stop = s.api!.events(id, {
          progress() {},
          done(status) { stop(); resolve((status.record?.pieces ?? []) as Piece[]); },
          error(message) { stop(); reject(new Error(message)); },
        });
      });
      if (!pieces.length) throw new Error('Oops! Cutting didn\'t produce any parts.');
      const download = async (query: string, name: string) => {
        const r = await fetch(`${s.api!.downloadUrl(id)}${query}`);
        if (!r.ok) throw await responseError(r);
        return new File([await r.blob()], name);
      };
      const project = parts ? await projectLeaves(await download('', 'cut.3mf'), o) : null;
      cuts = await Promise.all(pieces.map(async ({ side, frame }, k): Promise<Cutting> => {
        const base = baseName(o);
        const name = side.startsWith('dowel-') ? `${base}-Dowel-Connector-${side.slice(6)}` : pieces.length > 1 ? `${base}_${side === 'upper' ? 'A' : 'B'}` : base;
        const back = new THREE.Matrix4();
        if (frame) back.set(...([...frame, 0, 0, 0, 1] as Parameters<THREE.Matrix4['set']>));
        if (project) {
          if (!project[k]?.length) throw new Error('Oops! Cutting didn\'t produce any parts.');
          return { side, name, frame: back, leaves: project[k] };
        }
        const file = await download(`?piece=${side}`, `${name}.stl`), geometry = await loadMesh(file);
        return { side, name, frame: back, file, leaves: [{ geometry, world: new THREE.Matrix4().makeTranslation(...geometry.userData.sourceCentre as [number, number, number]), name, type: 'part' }] };
      }));
      loaded.push(...cuts.flatMap((x) => x.leaves.map((l) => l.geometry)));
    } finally {
      await s.api.cancel(id);
    }
    const placed: PlateObject[] = [];
    if (c.toParts) {
      const lower = cuts.find((x) => x.side === 'lower'), upper = cuts.find((x) => x.side === 'upper');
      if (!lower || !upper) throw new Error('Cut plane missed the model—nothing was split.');
      const leaves = [lower, upper].flatMap(({ side, name, frame, leaves: list }) => list.map((l) => ({ ...l, name: l.from?.name ?? (side === 'upper' ? name : baseName(o)), world: frame.clone().multiply(l.world) })))
        .filter((l, k, all) => l.type === 'part' || all.findIndex((x) => x.from === l.from) === k);
      const piece = await pieceObject(s, o, baseName(o), leaves, lower.file);
      piece.instances = o.instances.map((i) => pieceInstance(o, i, piece, leaves[0].world));
      placed.push(piece);
    } else {
      const others = s.objects.filter((ob) => ob.id !== o.id);
      const turned = (side: Piece['side']) => (side === 'upper' && (c.rotX !== 0 || c.rotY !== 0 || !!c.flipUpper)) || (side === 'lower' && c.placeLower);
      const order = (side: Piece['side']) => (side === 'lower' ? 0 : side === 'upper' ? 1 : 2);
      for (const { side, name, frame, leaves, file } of [...cuts].sort((a, b) => order(a.side) - order(b.side))) {
        const piece = await pieceObject(s, o, name, leaves, file);
        if (side === 'upper' && c.flipUpper) piece.rotX = 180;
        for (const i of o.instances) {
          const moved = pieceInstance(o, i, piece, frame.clone().multiply(leaves[0].world));
          if (turned(side) || (side === 'upper' && cuts.length > 1) || side.startsWith('dowel-')) {
            const box = instanceBox(piece, moved), at = box.getCenter(new THREE.Vector3()), size = box.getSize(new THREE.Vector3());
            const spot = nearestFreeSpot([...others, ...placed, piece], new THREE.Vector2(size.x + 4, size.y + 4), new THREE.Vector2(at.x, at.y), bedArea());
            if (spot) {
              moved.x += spot.x - at.x;
              moved.y += spot.y - at.y;
            }
          }
          piece.instances.push(moved);
        }
        placed.push(piece);
      }
    }
    if (signature !== plateSignature(getState())) throw new Error('Heads up—the plate changed while we were cutting the model. Give the cut another try!');
    placed.reverse();
    const objects = s.objects.flatMap((ob) => (ob.id === o.id ? placed : [ob]));
    const open = c.toParts ? [] : pieces.flatMap((p, k) => (p.open_edges > 0 ? [cuts[k].name] : []));
    undoable('Cut by Plane', () => setState({ objects, selected: { object: placed[0].id, instance: placed[0].instances[0].id, allInstances: true },
      gizmo: 'none', cut: null, toast: open.length ? `${open.join(', ')}: open edges after the cut.` : null, toastKind: null }));
  } catch (error) {
    loaded.forEach((g) => g.dispose());
    toast('cutperform_failed', { detail: error instanceof Error ? error.message : String(error) });
  } finally {
    busy = false;
    overlay.end();
  }
}

export async function keepAbove(height: number) {
  const end = beginStep('Keep the rest');
  try {
    for (const { id, instances: [inst] } of getState().objects) {
      const box = instanceBox(getState().objects.find((o) => o.id === id)!, inst);
      if (box.max.z <= height + .05) setState((s) => ({ objects: s.objects.filter((o) => o.id !== id), selected: null }));
      else if (box.min.z < height) {
        setState({ selected: { object: id, instance: inst.id, allInstances: true } });
        setState({ cut: { ...initialCut()!, z: height, keepLower: false } });
        await performCut();
        if (getState().objects.some((o) => o.id === id)) return;
      }
    }
    const { events } = getState(), slot = Number(events.filter((e) => e.type === 'change' && e.z <= height).at(-1)?.text), down = (z: number) => Math.max(0, Number((z - height).toFixed(3)));
    setState((s) => ({ selected: null, cut: null, events: events.filter((e) => e.z > height).map((e) => ({ ...e, z: down(e.z) })),
      objects: s.objects.map((o) => ({ ...o, extruder: slot || o.extruder, ranges: o.ranges?.map((r) => ({ ...r, z: [down(r.z[0]), down(r.z[1])] as [number, number] })).filter((r) => r.z[1] > 0) })) }));
  } finally {
    end();
  }
}
