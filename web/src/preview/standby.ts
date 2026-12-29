import { slowLink } from '../api/reconnect';
import { getState, type JobView } from '../state/store';
import type { LoadHandlers, PreviewData } from './data';
import { wholePartLayers } from './explain-record';

export interface MovesSource { key: string; url?: string; file?: File; shellLayers?: boolean }
interface Standby { key: string; data: PreviewData; cancel(): void; on: LoadHandlers | null }

const extendedJobs = new Set<string>();
let extendedView = false, standby: Standby | null = null, wanted: string | null = null;
export const extendJob = (id: string) => void extendedJobs.add(id);
export const setExtendedView = (on: boolean) => { extendedView = on; };

export function movesSource(job: JobView): MovesSource | null {
  const { api } = getState();
  if (job.state !== 'done' || !job.id || !api) return null;
  const extended = extendedJobs.has(job.id) || extendedView;
  return { key: `job:${job.id}${extended ? ':extended' : ''}`, url: api.movesUrl(job.id) + (extended ? '?extended=1' : ''), shellLayers: wholePartLayers(job.status?.record) };
}

export function dropStandby() {
  wanted = null;
  standby?.cancel();
  standby = null;
}

export async function prepareMoves(job: JobView) {
  const src = movesSource(job);
  if (!src || slowLink()) return;
  dropStandby();
  wanted = src.key;
  const { loadMoves } = await import('./data');
  if (wanted !== src.key) return;
  const own: Standby = { key: src.key, on: null, ...loadMoves(src, {
    header: (d) => own.on?.header(d),
    chunk: (d, start, count) => own.on?.chunk(d, start, count),
    done: (d) => own.on?.done(d),
    error: (d, message) => { if (own.on) own.on.error(d, message); else if (standby === own) standby = null; },
  }, job.colours) };
  standby = own;
}

export const standbyReady = (job: JobView) => !!standby?.data.header && standby.data.loaded > 0 && standby.key === movesSource(job)?.key;

export function takeStandby(key: string, on: LoadHandlers): { data: PreviewData; cancel(): void } | null {
  const own = standby;
  if (own?.key !== key) return null;
  wanted = standby = null;
  own.on = on;
  return { data: own.data, cancel: own.cancel };
}
