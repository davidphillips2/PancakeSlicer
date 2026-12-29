import * as THREE from 'three';
import { getState } from '../state/store';
import { instanceMatrix, partBox } from './geometry';
import { addMark, loadsOf, loadsTarget, loadsUi, marksUsed, pickMark, removeMark, setForce, setLoadsUi, worldForce, type MarkKind, type MarkRef } from './loadsTool';
import type { P3, StressRegion } from './stressLoads';
import { faceAt, markedFace, stressParts, type StressPart } from './stressRegions';

type V = THREE.Vector3;
export interface LoadsHit { instance: number; volume?: number; tri: number; distance: number }
interface Arrow { index: number; centre: V; grip: V; length: number; push: boolean; normal: V }

const FIXED = 0x262626, LOAD = 0xc2189b, SNAP = Math.cos(8 * Math.PI / 180);
const skin = (color: number, opacity: number) => new THREE.MeshBasicMaterial({ color, opacity, transparent: true, side: THREE.DoubleSide, depthWrite: false, polygonOffset: true, polygonOffsetFactor: -2, polygonOffsetUnits: -4 });
const SKINS: Record<MarkKind, { on: THREE.Material; off: THREE.Material; hover: THREE.Material }> = {
  anchors: { on: skin(FIXED, 1), off: skin(FIXED, 0.85), hover: skin(FIXED, 0.3) },
  loads: { on: skin(LOAD, 1), off: skin(LOAD, 0.7), hover: skin(LOAD, 0.3) },
};
const SOLID = new THREE.MeshBasicMaterial({ color: LOAD });
const SHAFT = new THREE.CylinderGeometry(1, 1, 1, 20).translate(0, 0.5, 0), HEAD = new THREE.ConeGeometry(1, 1, 28).translate(0, -0.5, 0), BALL = new THREE.SphereGeometry(1, 20, 14);
const UP = new THREE.Vector3(0, 1, 0), AXES = [[1, 0, 0], [-1, 0, 0], [0, 1, 0], [0, -1, 0], [0, 0, 1], [0, 0, -1]].map((a) => new THREE.Vector3(...a));

export class LoadsView {
  readonly group = new THREE.Group();
  private arrows: Arrow[] = [];
  private hovered: { part: StressPart; tri: number } | null = null;
  private turn: { arrow: Arrow; size: number } | null = null;

  constructor(scene: THREE.Scene) { scene.add(this.group); }

  sync() {
    this.group.clear();
    this.arrows = [];
    const target = getState().gizmo === 'loads' ? loadsTarget() : null;
    if (!target) { this.hovered = null; this.turn = null; return; }
    const { o, inst } = target, world = instanceMatrix(o, inst), all = loadsOf(o), ui = loadsUi(), min = partBox(o).min;
    const length = Math.min(60, Math.max(10, 0.3 * partBox(o).getSize(new THREE.Vector3()).length() * world.getMaxScaleOnAxis()));
    const picked = (kind: MarkKind, index: number) => ui.picked?.kind === kind && ui.picked.index === index;
    const put = (mesh: THREE.Object3D, m: THREE.Matrix4, order = 3) => {
      mesh.matrixAutoUpdate = false;
      mesh.matrix.copy(m);
      mesh.renderOrder = order;
      mesh.raycast = () => {};
      this.group.add(mesh);
    };
    const show = (kind: MarkKind, r: StressRegion, index: number) => {
      const found = markedFace(o, r), material = SKINS[kind][picked(kind, index) ? 'on' : 'off'];
      if (found) put(new THREE.Mesh(found.face.drawn, material), world.clone().multiply(found.part.matrix));
      else {
        const dots = new THREE.InstancedMesh(BALL, material, r.points.length);
        r.points.forEach((p, i) => dots.setMatrixAt(i, new THREE.Matrix4().makeTranslation(p[0] + min.x, p[1] + min.y, p[2] + min.z).scale(new THREE.Vector3(r.radius, r.radius, r.radius))));
        put(dots, world);
      }
      if (kind !== 'loads') return;
      const centre = found ? found.face.centre.clone().applyMatrix4(found.part.matrix)
        : r.points.reduce((sum, p) => sum.add(new THREE.Vector3(...p)), new THREE.Vector3()).divideScalar(r.points.length).add(min);
      const facing = found && found.face.normal.length() > 0.3 ? found.face.normal.clone().transformDirection(found.part.matrix).transformDirection(world) : new THREE.Vector3();
      const force = picked(kind, index) && ui.turning ? new THREE.Vector3(...ui.turning) : worldForce(o, inst, r.force!);
      const held = this.turn?.arrow.index === index ? this.turn.arrow.push : undefined, direction = force.clone().normalize();
      const push = held ?? direction.dot(facing) <= 0, start = centre.applyMatrix4(world);
      const grip = start.clone().addScaledVector(direction, push ? -length : length), tail = push ? grip : start, tip = push ? start : grip;
      const turned = new THREE.Quaternion().setFromUnitVectors(UP, direction), thick = length * (picked(kind, index) ? 0.024 : 0.016), head = length * 0.24;
      const at = (p: V, scale: V) => new THREE.Matrix4().compose(p, turned, scale);
      put(new THREE.Mesh(SHAFT, SOLID), at(tail, new THREE.Vector3(thick, length - head, thick)), 5);
      put(new THREE.Mesh(HEAD, SOLID), at(tip, new THREE.Vector3(3 * thick, head, 3 * thick)), 5);
      if (push) put(new THREE.Mesh(BALL, SOLID), at(tail, new THREE.Vector3(2 * thick, 2 * thick, 2 * thick)), 5);
      this.arrows.push({ index, centre: start, grip, length, push, normal: facing });
    };
    if (marksUsed(o)) {
      all.anchors.forEach((r, i) => show('anchors', r, i));
      all.loads.forEach((r, i) => show('loads', r, i));
    }
    if (this.hovered && !this.turn) {
      const face = faceAt(this.hovered.part.geometry, this.hovered.tri);
      if (face) put(new THREE.Mesh(face.drawn, SKINS[ui.kind].hover), world.clone().multiply(this.hovered.part.matrix), 4);
    }
  }

  private gripAt(ray: THREE.Ray): Arrow | undefined {
    return this.arrows.filter((a) => ray.distanceSqToPoint(a.grip) < (0.12 * a.length) ** 2)
      .sort((a, b) => a.grip.distanceToSquared(ray.origin) - b.grip.distanceToSquared(ray.origin))[0];
  }

  private partOf(hit: LoadsHit | undefined): StressPart | undefined {
    const target = loadsTarget();
    return target && hit?.instance === target.inst.id ? stressParts(target.o).find((p) => p.volume === hit.volume) : undefined;
  }

  private markAt(part: StressPart, tri: number): MarkRef | null {
    const target = loadsTarget();
    if (!target) return null;
    const { o } = target, all = loadsOf(o);
    for (const kind of ['loads', 'anchors'] as const) {
      const index = all[kind].findIndex((r) => { const m = markedFace(o, r); return !!m && m.part.volume === part.volume && m.face.tris.has(tri); });
      if (index >= 0) return { kind, index };
    }
    return null;
  }

  hover(ray: THREE.Ray, hit: LoadsHit | undefined): 'grab' | 'pointer' | '' {
    const grip = this.gripAt(ray), part = grip ? undefined : this.partOf(hit), next = part && !this.markAt(part, hit!.tri) ? { part, tri: hit!.tri } : null;
    const face = next && faceAt(next.part.geometry, next.tri), was = this.hovered && faceAt(this.hovered.part.geometry, this.hovered.tri);
    if (face !== was) { this.hovered = next; this.sync(); }
    return grip ? 'grab' : part ? 'pointer' : '';
  }

  leave() {
    if (!this.hovered) return;
    this.hovered = null;
    this.sync();
  }

  down(ray: THREE.Ray, hit: LoadsHit | undefined, remove: boolean): 'turn' | 'mark' | null {
    const target = loadsTarget();
    if (!target) return null;
    const grip = remove ? undefined : this.gripAt(ray);
    if (grip) {
      const force = worldForce(target.o, target.inst, loadsOf(target.o).loads[grip.index].force!);
      this.turn = { arrow: grip, size: force.length() };
      setLoadsUi({ kind: 'loads', picked: { kind: 'loads', index: grip.index }, turning: force.toArray() as P3 });
      return 'turn';
    }
    const part = this.partOf(hit);
    if (!part) return null;
    const mark = this.markAt(part, hit!.tri);
    if (remove) { if (mark) removeMark(target.o, mark); return mark ? 'mark' : null; }
    this.hovered = null;
    if (mark) pickMark(target.o, mark);
    else addMark(target.o, target.inst, part, hit!.tri);
    return 'mark';
  }

  drag(ray: THREE.Ray) {
    if (!this.turn) return;
    const { arrow, size } = this.turn, at = ray.intersectSphere(new THREE.Sphere(arrow.centre, arrow.length), new THREE.Vector3()) ?? ray.closestPointToPoint(arrow.centre, new THREE.Vector3());
    const direction = at.sub(arrow.centre).multiplyScalar(arrow.push ? -1 : 1).normalize();
    const snapped = [...AXES, ...(arrow.normal.length() > 0.3 ? [arrow.normal, arrow.normal.clone().negate()] : [])].find((a) => a.dot(direction) > SNAP * a.length());
    setLoadsUi({ turning: (snapped ? snapped.clone().normalize() : direction).multiplyScalar(size).toArray() as P3 });
  }

  release(keep: boolean) {
    const turn = this.turn, { turning } = loadsUi(), target = loadsTarget();
    this.turn = null;
    if (!turn) return;
    if (keep && turning && target) setForce(target.o, target.inst, turn.arrow.index, new THREE.Vector3(...turning));
    setLoadsUi({ turning: null });
  }

  get turning() { return !!this.turn; }
}
