import type { PresetType } from '../api/types';
import type { State } from '../state/store';
import { recordOf } from './view';

export function scopePrinters(s: State, type: PresetType, key: string): string[] {
  if (type === 'machine') return [];
  const listed = (recordOf(s, type, key) as { printers?: string[] } | undefined)?.printers;
  if (!listed?.length) return [];
  const live = new Set(s.records.printers.filter((p) => !p.archived).map((p) => p.id));
  return listed.filter((id) => live.has(id));
}

export function shownForPrinter(s: State, type: PresetType, key: string, printer = s.printer): boolean {
  const printers = scopePrinters(s, type, key);
  return !printers.length || printers.includes(printer);
}

export function scopeNote(s: State, type: PresetType, key: string): string {
  const printers = scopePrinters(s, type, key);
  if (!printers.length) return '';
  const names = printers.map((id) => s.records.printers.find((p) => p.id === id)?.name ?? id);
  return names.length > 2 ? `For ${names.length} printers` : `For ${names.join(', ')}`;
}
