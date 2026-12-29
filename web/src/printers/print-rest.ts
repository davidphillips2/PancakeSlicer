import { appUrl } from '../app-url';
import { numberDialog } from '../components/Ask';
import type { StoredDocBase } from '../persist/backend';
import { copyProjectVersion } from '../flow/project';
import type { Transfer } from '../flow/transfer';
import { toast } from '../state/store';

export const canPrintRest = (t: Transfer | undefined): t is Transfer => !!t?.project && !!t.version && (t.job_end === 'failed' || t.job_end === 'cancelled');

export async function printRest(t: Transfer) {
  const path = appUrl(`/api/versions/${encodeURIComponent(t.project!)}/${t.version}`);
  try {
    const [{ serviceJson }, { projectJson }, { keepAbove }] = await Promise.all([import('../persist/service'), import('../persist/project-wire'), import('../plater/cutPerform')]);
    const { tops } = (await serviceJson<{ tops: number[] }>(`${path}/layers`))!;
    const good = await numberDialog('Print the rest', 'Good up to (mm)', tops[(t.layer ?? 0) - 2] ?? '', 0, tops.at(-2) ?? 1000, .01);
    if (!good) return;
    const height = tops.reduce((a, b) => Math.abs(b - good) < Math.abs(a - good) ? b : a, tops[0] ?? Number(good.toFixed(2)));
    const record = (await projectJson<{ meta: { name: string }; doc: StoredDocBase }>(path))!;
    if (await copyProjectVersion(t.project!, record, `${record.meta.name} from ${height} mm`)) await keepAbove(height);
  } catch (e) {
    toast('versions_failed', { detail: e instanceof Error ? e.message : String(e) });
  }
}
