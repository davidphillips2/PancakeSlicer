import { useState } from 'react';
import type { Config } from '../api/types';
import { CALIBRATION_NAMES, CALIBRATION_RUNS, calibrationReading, calibrationRuns, calibrationValue, type CalibrationRun, type CalibrationSave } from '../calibration-result';
import { display } from '../profiles/format';
import { calibrationIndex, calibrationResult, saveCalibrationResult, type CalibrationTarget } from '../profiles/save-to-profile';
import { slotFilaments } from '../profiles/slots';
import { valueAt } from '../multinozzle/config';
import { recordOf, useAskedValues } from '../profiles/view';
import { usePreference } from '../saved-preferences';
import { getState, setState, useStore } from '../state/store';
import { Dropdown } from './Dropdown';
import { Modal, ModalBody, ModalFooter, ModalTitle } from './Modal';

const NAMES: Record<string, [string, string]> = {
  nozzle_temperature: ['Nozzle temperature', '℃'], pressure_advance: ['Pressure advance', ''], enable_pressure_advance: ['Enable pressure advance', ''],
  filament_flow_ratio: ['Flow ratio', ''], filament_retraction_length: ['Retraction length', 'mm'], filament_max_volumetric_speed: ['Max volumetric speed', 'mm³/s'],
};
const close = () => setState({ calibDialog: null });

function Result({ run, runs }: { run: CalibrationRun; runs: CalibrationRun[] }) {
  const filament = useAskedValues({ type: 'filament', id: run.filament, printer: run.printer, extruder: run.extruder });
  const machine = useAskedValues({ type: 'machine', id: run.printer });
  const filamentName = useStore((s) => recordOf(s, 'filament', run.filament)?.name ?? ''), printerName = useStore((s) => recordOf(s, 'machine', run.printer)?.name ?? '');
  const inProject = useStore((s) => s.printer === run.printer && slotFilaments(s).includes(run.filament));
  const [entry, setEntry] = useState(''), [picked, setPicked] = useState<CalibrationTarget | null>(null);
  const [saving, setSaving] = useState(false), [error, setError] = useState<string | null>(null);
  const ready = filament?.state === 'ready' && machine?.state === 'ready';
  const filamentValues: Config = filament?.values ?? {}, machineValues: Config = machine?.values ?? {};
  const own = (type: 'filament' | 'machine', key: string) => {
    const config = type === 'filament' ? filamentValues : machineValues, v = valueAt(config[key], calibrationIndex(getState(), run, type, key, config));
    return v === '' || v === 'nil' ? undefined : v;
  };
  const byPrinter = run.test === 'retraction' && ready && own('filament', 'filament_retraction_length') === undefined;
  const targets: { value: CalibrationTarget; label: string }[] = [
    ...(byPrinter ? [{ value: 'printer' as const, label: printerName }] : []),
    { value: 'calibration', label: `${filamentName} for ${printerName}` }, { value: 'filament', label: filamentName },
    ...(inProject ? [{ value: 'project' as const, label: 'This project' }] : []),
  ];
  const target = targets.find((t) => t.value === picked)?.value ?? targets[0].value;
  const reading = calibrationReading(run), value = calibrationValue(run, entry);
  const current = (key: string) => own('filament', key) ?? (key === 'filament_retraction_length' ? own('machine', 'retraction_length') : undefined);
  const next = value === null ? null : calibrationResult(run, value);
  const rows = Object.keys(calibrationResult(run, 0)).filter((key) => key !== 'enable_pressure_advance' || String(own('filament', key) ?? '0') !== '1');
  const save = async () => {
    if (value === null || saving || !filament || !machine) return;
    setSaving(true); setError(null);
    try { await saveCalibrationResult(run, value, target, filament, machine); close(); }
    catch (e) { setError(e instanceof Error ? e.message : String(e)); setSaving(false); }
  };
  return <form onSubmit={(e) => { e.preventDefault(); void save(); }}>
    <ModalBody className="modal-fields">
      <div className="form-row"><span>Test</span><Dropdown className="combo" aria-label="Test" value={run.test} options={runs.map((r) => ({ value: r.test, label: CALIBRATION_NAMES[r.test] }))}
        onValueChange={(test) => setState({ calibDialog: `save:${test}` as CalibrationSave })}/></div>
      {'options' in reading
        ? <div className="form-row"><span>{reading.label}</span><Dropdown className="combo" aria-label={reading.label} value={entry || undefined} options={reading.options} onValueChange={setEntry}/></div>
        : <label className="form-row"><span>{reading.label}</span><span className="modal-unit"><input className="text num" type="number" step="any" min={reading.min} max={reading.max} value={entry}
          aria-invalid={entry !== '' && value === null} onChange={(e) => setEntry(e.target.value)}/><span>{`${reading.min}–${reading.max}${reading.unit && ` ${reading.unit}`}`}</span></span></label>}
      {rows.map((key) => <div key={key} className="form-row"><span>{NAMES[key][0]}</span>
        <output className="calib-result">{display(key, current(key))} → {next ? display(key, next[key]) : '—'}{NAMES[key][1] && ` ${NAMES[key][1]}`}</output></div>)}
      <div className="form-row"><span>Save to</span><Dropdown className="combo" aria-label="Save to" value={target} options={targets} onValueChange={(v) => setPicked(v as CalibrationTarget)}/></div>
      {error && <p className="modal-error" role="alert">{error}</p>}
    </ModalBody>
    <ModalFooter><button type="button" className="btn" onClick={close}>Cancel</button><button type="submit" className="btn-primary" disabled={value === null || !ready || saving}>Save</button></ModalFooter>
  </form>;
}

export default function CalibSaveDialog({ which }: { which: CalibrationSave }) {
  usePreference(CALIBRATION_RUNS);
  useStore((s) => s.records);
  const runs = calibrationRuns(getState()), run = runs.find((r) => `save:${r.test}` === which);
  return <Modal size="m" label="Save calibration result" onClose={close}>
    <ModalTitle title="Save calibration result" onClose={close}/>
    {run && <Result key={`${run.test}:${run.at}`} run={run} runs={runs}/>}
  </Modal>;
}
