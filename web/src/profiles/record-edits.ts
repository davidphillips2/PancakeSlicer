import { getState } from '../state/store';
import { getRecord, INSTALLED, recordKey, type NozzleRecord, type PrinterRecord } from './records';
import { commitRecords } from './transactions';

export const printerRecord = (id: string): PrinterRecord | undefined => getRecord(getState().records, recordKey('printer', id)) as PrinterRecord | undefined;

export function setPrinterNozzle(printerId: string, i: number, patch: Partial<NozzleRecord>): Promise<unknown> {
  const printer = printerRecord(printerId);
  if (!printer || printer.archived) return Promise.reject(new Error('Pick a saved printer first!'));
  if (!printer.nozzles[i]) return Promise.reject(new Error(`Hmm, ${printer.name} doesn't have a ${i + 1} nozzle.`));
  if (patch.diameter !== undefined && !(patch.diameter >= 0.1 && patch.diameter <= 2)) return Promise.reject(new Error('Nozzles have to be between 0.1 and 2 mm!'));
  const nozzles = printer.nozzles.map((n, at) => at === i ? { ...n, ...patch } : { ...n });
  for (const field of ['volume', 'type'] as const) if (patch[field] !== undefined) for (const n of nozzles) n[field] ??= INSTALLED[field];
  if (patch.offset !== undefined) for (const n of nozzles) n.offset ??= [0, 0];
  return commitRecords([{ kind: 'printer', record: { ...printer, nozzles } }], { label: 'Nozzle' });
}
