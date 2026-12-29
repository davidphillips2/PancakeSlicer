import * as THREE from 'three';
import { bedArea } from '../actions';
import { beginBusy } from '../state/busy';
import { getState, toast, type PlateObject } from '../state/store';
import { pieceInstance, pieceObject, type Leaf } from './cutPerform';
import { bakeStl, bedBounds, instanceBox, instanceMatrix, objectMatrix } from './geometry';
import { meshJob } from './meshOps';
import { facesAround, flatOutlines } from './measure';
import { addPlateWith } from './plates';

export interface Spot { geometry: THREE.BufferGeometry; matrix: THREE.Matrix4; tri: number; local: THREE.Vector3 }

const MARGIN = 4.013, DEEP = 5.013, AROUND = 12.013, LARGEST = 60;
const AXES = ['x', 'y', 'z'] as const;

function boxAround({ geometry, tri, local }: Spot, toPart: THREE.Matrix4): THREE.Box3 {
  const at = local.clone().applyMatrix4(toPart), p = geometry.attributes.position, index = geometry.index!;
  const near = (reach: number) => new THREE.Box3(at.clone().subScalar(reach), at.clone().addScalar(reach));
  const small = (box: THREE.Box3, skip = [false, false, false]) => AXES.every((k, i) => skip[i] || box.max[k] - box.min[k] <= LARGEST);
  const up = new THREE.Vector3(0, 0, 1).transformDirection(toPart.clone().invert());
  const face = new THREE.Triangle(), n = new THREE.Vector3();
  for (const joins of [(next: THREE.Vector3, from: THREE.Vector3) => next.dot(from) > 0.8, (next: THREE.Vector3, from: THREE.Vector3) => Math.abs(next.dot(up)) + Math.abs(from.dot(up)) < 0.1]) {
    const box = new THREE.Box3(), first = new THREE.Vector3(), facing = [0, 0, 0];
    let area = 0, wraps = false;
    for (const f of facesAround(geometry, tri, joins)) {
      [face.a, face.b, face.c].forEach((v, k) => box.expandByPoint(v.fromBufferAttribute(p, index.getX(3 * f + k)).applyMatrix4(toPart)));
      const a = face.getArea();
      face.getNormal(n);
      if (!area) first.copy(n);
      wraps ||= n.dot(first) < 0;
      n.toArray().forEach((v, k) => { facing[k] += Math.abs(v) * a; });
      area += a;
    }
    const along = facing.map((v) => v < 0.05 * area);
    if (!wraps || !small(box, along)) continue;
    const middle = at.clone().max(box.min.clone().addScalar(DEEP)).min(box.max.clone().subScalar(DEEP));
    box.expandByScalar(MARGIN);
    AXES.forEach((k, i) => {
      if (!along[i]) return;
      box.min[k] = Math.max(box.min[k], middle[k] - DEEP);
      box.max[k] = Math.min(box.max[k], middle[k] + DEEP);
    });
    return box;
  }
  const outlines = flatOutlines(geometry, tri).map((loop) => {
    const points = loop.map((v) => v.clone().applyMatrix4(toPart)), box = new THREE.Box3().setFromPoints(points);
    return { box, size: box.getSize(new THREE.Vector3()).length(), gap: Math.min(...points.map((v) => v.distanceTo(at))) };
  }).filter((o) => o.size > 3).sort((a, b) => b.size - a.size);
  const outline = outlines[0] && small(outlines[0].box) ? outlines[0] : outlines.filter((o) => o.gap < AROUND && small(o.box)).sort((a, b) => a.gap - b.gap)[0];
  return outline ? outline.box.expandByScalar(MARGIN).union(near(DEEP)) : near(AROUND);
}

export async function addTestPiece(o: PlateObject, instance: number | undefined, spot: Spot) {
  const s = getState(), inst = o.instances.find((i) => i.id === instance) ?? o.instances[0];
  const toPart = instanceMatrix(o, inst).multiply(objectMatrix(o).invert()).invert().multiply(spot.matrix);
  const overlay = beginBusy('Making test piece');
  try {
    const box = boxAround(spot, toPart), size = box.getSize(new THREE.Vector3()), centre = box.getCenter(new THREE.Vector3());
    const block = await bakeStl({ ...o, geometry: new THREE.BoxGeometry(size.x, size.y, size.z) }, new THREE.Matrix4().makeTranslation(centre));
    const leaves: Leaf[] = [];
    for (const v of [undefined, ...o.volumes ?? []]) {
      const world = objectMatrix(o), geometry = v?.geometry ?? o.geometry, name = v?.name ?? o.name, type = v?.type ?? 'part';
      if (v) world.multiply(new THREE.Matrix4().fromArray(v.matrix));
      geometry.computeBoundingBox();
      if (!geometry.boundingBox!.clone().applyMatrix4(world).intersectsBox(box.clone().expandByScalar(-0.2))) continue;
      if (type !== 'part') { leaves.push({ geometry, world, name, type, from: v }); continue; }
      const raw = await meshJob('boolean', { boolean_op: 'intersection' }, [[await bakeStl({ ...o, geometry }, world), 'a.stl'], [block, 'b.stl']], name)
        .catch((error) => { if (/empty result/.test(String(error))) return null; throw error; });
      if (!raw?.geometry.attributes.position.count) continue;
      const cut = (await meshJob('repair', {}, [[raw.file, 'mesh.stl']], name)).geometry;
      leaves.push({ geometry: cut, world: new THREE.Matrix4().makeTranslation(...cut.userData.sourceCentre as [number, number, number]), name, type, from: v });
    }
    leaves.sort((a, b) => Number(b.type === 'part') - Number(a.type === 'part'));
    if (leaves[0]?.type !== 'part') throw new Error('There is nothing to print around that spot.');
    const piece = await pieceObject(s, o, `${o.name.replace(/\.(stl|obj|3mf|stp|step)$/i, '')} test piece`, leaves);
    const placed = pieceInstance(o, inst, piece, leaves[0].world), at = instanceBox(piece, placed).getCenter(new THREE.Vector3()), bed = bedBounds(bedArea()).center;
    piece.instances = [{ ...placed, x: placed.x + bed.x - at.x, y: placed.y + bed.y - at.y }];
    addPlateWith([piece], 'Print a test piece');
  } catch (error) {
    toast('operations_failed', { detail: error instanceof Error ? error.message : String(error) });
  } finally {
    overlay.end();
  }
}
