import { Matrix4, Quaternion, Vector3 } from 'three';
import { firstLayer, jobFields } from '../slice-input';
import { beginBusy } from '../state/busy';
import { undoable } from '../state/history';
import { getState, setState, toast } from '../state/store';
import { alone } from '../stress-preview';
import { readsStressFile } from '../stress';
import { plateJson } from './geometry';
import { fits } from './orientPrompt';
import { withRotation } from './rotation';
import { stressObject } from './stressOverlay';

interface Pose { up: [number, number, number]; current: boolean; steady: boolean; strength: number }
interface Answer { schema?: string; objects?: { error?: string; poses?: Pose[] }[] }

let busy = false;

const turnUp = (up: [number, number, number]) => {
  const e = new Matrix4().makeRotationFromQuaternion(new Quaternion().setFromUnitVectors(new Vector3(...up).normalize(), new Vector3(0, 0, 1))).elements;
  return [e[0], e[4], e[8], e[1], e[5], e[9], e[2], e[6], e[10]];
};

export async function orientForStrength() {
  const s = getState(), o = stressObject(s), api = s.api;
  if (busy || !api || api.mock || !o || o.project || s.tab !== 'prepare') return;
  busy = true;
  const overlay = beginBusy('Orienting objects');
  try {
    const { plate, files } = await plateJson([alone(o, s)], firstLayer(s), readsStressFile(s));
    const id = await api.submit({ ...jobFields(s), events: [], plate, files, output: 'gcode', strength_orient: true });
    let answer: Answer | undefined;
    try {
      answer = await new Promise<Answer | undefined>((resolve, reject) => {
        const stop = api.events(id, {
          progress() {},
          done(status) { stop(); resolve(status.record as unknown as Answer | undefined); },
          error(message) { stop(); reject(new Error(message)); },
        });
      });
    } finally {
      await api.cancel(id, true).catch(() => undefined);
    }
    const found = answer?.schema === 'pancake.strength-orient.v1' ? answer.objects?.[0] : undefined;
    if (!found?.poses) throw new Error(found?.error ?? 'No way to turn this part came back');
    if (getState().objects.find((x) => x.id === o.id) !== o) throw new Error('The part changed while it was being worked out. Try again.');
    const pose = found.poses.find((p) => p.current || p.steady && fits(o, turnUp(p.up)));
    if (!pose || pose.current) return toast('already_best_orientation', { n: 1 });
    const turned = withRotation(o, turnUp(pose.up));
    undoable('Orient for strength', () => setState((st) => ({ objects: st.objects.map((x) => (x.id === o.id ? turned : x)), toast: null })));
  } catch (error) {
    toast('operations_failed', { detail: error instanceof Error ? error.message : String(error) });
  } finally {
    busy = false;
    overlay.end();
  }
}
