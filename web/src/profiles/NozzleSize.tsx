import { Dropdown, type DropdownOption } from '../components/Dropdown';
import { toast, useStore } from '../state/store';
import { useMachine } from '../flow/fsm';
import { nozzleSize } from '../flow/nozzle-size';
import { lineRead, useCatalogRead } from '../catalog/read';
import { nozzlePresets, switchNozzle } from './nozzle-switch';
import { extruderLabel } from '../multinozzle/config';
import type { CatalogPrinter } from '../catalog/types';

const OTHER = 'other';
const mm = (n: number) => `${Math.round(n * 1000) / 1000} mm`;

export function NozzleSize({ printerId, disabled, grid, label }: { printerId: string; disabled?: boolean; grid?: boolean; label?: string }) {
  const model = useStore((s) => s.records.printers.find((p) => p.id === printerId && !p.archived)?.model);
  return model ? <NozzleSizes printerId={printerId} model={model} disabled={disabled} grid={grid} label={label}/> : null;
}
function NozzleSizes({ printerId, model, disabled, grid, label }: { printerId: string; model: string; disabled?: boolean; grid?: boolean; label?: string }) {
  const printer = useStore((s) => s.records.printers.find((p) => p.id === printerId));
  const line = useCatalogRead(lineRead('printers', model)).value as CatalogPrinter | null;
  if (!printer || !line) return null;
  const count = printer.nozzles.length, presets = nozzlePresets(printer, line), catalog = [...new Set(line.variants.filter((v) => v.default).map((v) => Number(v.nozzle)))];
  const rowLabel = (i: number) => count === 1 ? (label ?? 'Nozzle') : `${extruderLabel(i, count, printer.vendor === 'BBL')}${label ? ` ${label.toLowerCase()}` : ''}`;
  const options = (i: number): DropdownOption[] => {
    const sizes = new Map(catalog.map((size) => [size, '']));
    for (const { diameter, variant } of [...presets.map((p) => ({ diameter: p.diameter, variant: p.variants[i] })), printer.nozzles[i]]) {
      if (variant !== printer.nozzles[i].variant && sizes.has(diameter)) continue;
      const based = Number(line.variants.find((v) => v.id === variant)?.nozzle);
      sizes.set(diameter, Number.isFinite(based) && based !== diameter ? `based on ${mm(based)}` : '');
    }
    return [...[...sizes].sort(([a], [b]) => a - b).map(([size, sub]) => ({ value: String(size), label: mm(size), sub })), { value: OTHER, label: 'Other size…' }];
  };
  return <div className={grid ? 'nozzle-sizes grid' : 'nozzle-sizes'}>
    {printer.nozzles.map((n, i) => <NozzleRow key={i} printerId={printerId} extruder={i} label={rowLabel(i)} diameter={n.diameter} options={options(i)} disabled={disabled} grid={grid}/>)}
  </div>;
}

function NozzleRow({ printerId, extruder, label, diameter, options, disabled, grid }: { printerId: string; extruder: number; label: string; diameter: number; options: DropdownOption[]; disabled?: boolean; grid?: boolean }) {
  const m = nozzleSize(`${printerId}:${extruder}`), snap = useMachine(m), saving = snap.value === 'saving';
  const run = (size: number) => {
    m.send({ type: 'SAVE' });
    const request = m.get().context.request;
    switchNozzle(printerId, size, extruder).then(() => m.send({ type: 'SAVED', request }), (e) => { const error = e instanceof Error ? e.message : String(e); m.send({ type: 'FAIL', request, error }); toast('nozzlesize_failed', { detail: error }); });
  };
  const pick = (value: string) => {
    if (value === OTHER) { m.send({ type: 'OTHER', text: String(diameter) }); return; }
    if (Number(value) !== diameter) run(Number(value));
  };
  const typed = Number(snap.context.text), valid = typed >= 0.1 && typed <= 2;
  const control = snap.value === 'entering'
    ? <span className="nozzle-other">
        <input className="text" type="number" min={0.1} max={2} step="any" aria-label={`${label} diameter in mm`} value={snap.context.text} autoFocus
          onChange={(e) => m.send({ type: 'TYPE', text: e.target.value })}
          onKeyDown={(e) => { if (e.key === 'Enter' && valid) run(typed); else if (e.key === 'Escape') { e.preventDefault(); e.stopPropagation(); m.send({ type: 'CANCEL' }); } }}/>
        <span className="opt-unit">mm</span>
        <button type="button" className="btn primary" disabled={!valid} onClick={() => run(typed)}>Apply</button>
        <button type="button" className="btn" onClick={() => m.send({ type: 'CANCEL' })}>Cancel</button>
      </span>
    : <Dropdown className="combo two-line" aria-label={`${label} size`} disabled={disabled || saving} value={String(diameter)} options={options} onValueChange={pick}/>;
  return <div className={grid ? 'opt-line' : 'nozzle-row'}><span className="opt-label">{label}</span><span className="opt-field">{control}</span></div>;
}
