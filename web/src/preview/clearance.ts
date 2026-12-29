import { loadHead } from '../heads';

const DEFAULT = { margin: 0.3, floor: 1 };
let scale = DEFAULT;
let loaded = '';

export const clearanceScale = () => scale;

export async function loadClearanceScale(record: Record<string, unknown> | undefined): Promise<boolean> {
  const report = record?.nonplanar_report as { head?: unknown } | undefined;
  const id = typeof report?.head === 'string' ? report.head : '';
  if (!id || id === loaded) return false;
  loaded = id;
  const head = await loadHead(id).catch(() => null);
  if (loaded !== id) return false;
  if (!head) { loaded = ''; const changed = scale !== DEFAULT; scale = DEFAULT; return changed; }
  const floors = head.boxes.filter((b) => !b.nozzle && b.min[2] > 0).map((b) => b.min[2]);
  scale = { margin: head.margin, floor: floors.length ? Math.min(...floors) : Math.max(1, head.margin) };
  return true;
}
