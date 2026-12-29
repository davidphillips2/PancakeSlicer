import { useState, useSyncExternalStore } from 'react';
import { preferenceJson, savePreferences } from '../saved-preferences';
import { Check } from './Check';
import { Modal, ModalBody, ModalFooter, ModalTitle } from './Modal';

export interface StepImportOptions { linear: number; angle: number; split: boolean }

const KEY = 'orca.web.stepImport';
const LINEAR = { min: 0.001, max: 0.1, value: 0.003 };
const ANGLE = { min: 0.01, max: 1, value: 0.5 };

type Pending = { title: string; resolve(options: StepImportOptions | null): void };
let current: Pending | null = null;
const listeners = new Set<() => void>();
const show = (next: Pending | null) => { current = next; listeners.forEach((l) => l()); };

export const savedStepOptions = (): StepImportOptions => {
  const saved = preferenceJson<Partial<StepImportOptions>>(KEY, {});
  return { linear: Number(start(saved.linear, LINEAR)), angle: Number(start(saved.angle, ANGLE)), split: saved.split === true };
};
export const stepImportDialog = (title: string) => new Promise<StepImportOptions | null>((resolve) => {
  current?.resolve(null);
  show({ title, resolve });
});

const inside = (text: string, { min, max }: { min: number; max: number }) => text.trim() !== '' && Number(text) >= min && Number(text) <= max;
const start = (saved: unknown, range: typeof LINEAR) => String(inside(String(saved ?? ''), range) ? saved : range.value);

function StepImportDialog({ pending }: { pending: Pending }) {
  const [saved] = useState(() => preferenceJson<Partial<StepImportOptions>>(KEY, {}));
  const [linear, setLinear] = useState(() => start(saved.linear, LINEAR));
  const [angle, setAngle] = useState(() => start(saved.angle, ANGLE));
  const [split, setSplit] = useState(saved.split === true);
  const linearOk = inside(linear, LINEAR), angleOk = inside(angle, ANGLE);
  const problem = !linearOk ? `Linear deflection: ${LINEAR.min}–${LINEAR.max} mm.` : !angleOk ? `Angular deflection: ${ANGLE.min}–${ANGLE.max} rad.` : null;
  const done = (options: StepImportOptions | null) => { show(null); pending.resolve(options); };
  const submit = () => {
    if (problem) return;
    const options = { linear: Number(linear), angle: Number(angle), split };
    savePreferences({ [KEY]: JSON.stringify(options) });
    done(options);
  };
  return (
    <Modal size="s" label={pending.title} onClose={() => done(null)}>
      <form method="dialog" onSubmit={(e) => { e.preventDefault(); submit(); }}>
        <ModalTitle title={pending.title} onClose={() => done(null)} />
        <ModalBody className="modal-fields">
          <label className="form-row"><span>Linear deflection</span><span className="modal-unit">
            <input className="text num" type="number" min={LINEAR.min} max={LINEAR.max} step="any" value={linear} aria-invalid={!linearOk || undefined} onChange={(e) => setLinear(e.target.value)} /><span>mm</span></span></label>
          <label className="form-row"><span>Angular deflection</span><span className="modal-unit">
            <input className="text num" type="number" min={ANGLE.min} max={ANGLE.max} step="any" value={angle} aria-invalid={!angleOk || undefined} onChange={(e) => setAngle(e.target.value)} /><span>rad</span></span></label>
          <label className="modal-check"><Check checked={split} onCheckedChange={setSplit} />Split compound into parts</label>
          {problem && <p className="modal-error" role="alert">{problem}</p>}
        </ModalBody>
        <ModalFooter>
          <button type="button" className="btn" onClick={() => done(null)}>Cancel</button>
          <button type="submit" className="btn-primary" disabled={!!problem}>Import</button>
        </ModalFooter>
      </form>
    </Modal>
  );
}

export function StepImportHost() {
  const pending = useSyncExternalStore((l) => { listeners.add(l); return () => void listeners.delete(l); }, () => current);
  return pending ? <StepImportDialog pending={pending} /> : null;
}
