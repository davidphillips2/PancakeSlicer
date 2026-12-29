import { loadMesh } from './geometry';
import { getState, setState, toast } from '../state/store';
import { undoable } from '../state/history';
import { T3 } from '../three-runtime';
import { carryPaint } from './paint';
export type { SimplificationInfo } from './simplify-core';

const requests = new Map<number, number>();

export async function setKeepOriginal(id: number, keep: boolean): Promise<void> {
  const object = getState().objects.find((o) => o.id === id);
  if (!object?.simplification || object.project || object.native || object.volumes?.length) return;
  const token = (requests.get(id) ?? 0) + 1;
  requests.set(id, token);
  const geometry = await loadMesh(object.source, undefined, !keep).catch((err: unknown) => { toast('simplify_failed', { detail: String(err) }); return null; });
  if (!geometry) return;
  const live = getState().objects.find((o) => o.id === id);
  if (requests.get(id) !== token || !live || live.geometry !== object.geometry || live.volumes?.length) { geometry.dispose(); return; }
  const centre = (g: typeof geometry) => new T3.Vector3(...g.userData.sourceCentre as [number, number, number]);
  const paint = carryPaint(live, geometry, new T3.Matrix4().setPosition(centre(geometry).sub(centre(live.geometry))));
  const info = keep ? { ...object.simplification, kept: 'original' as const } : geometry.userData.simplification ?? object.simplification;
  undoable(keep ? 'Keep original' : 'Simplify', () => setState((s) => ({
    objects: s.objects.map((o) => o.id === id ? { ...o, geometry, simplification: info, paint } : o),
  })));
}
