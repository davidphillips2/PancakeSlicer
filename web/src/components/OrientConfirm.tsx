import { setState, useStore, type OrientSlice } from '../state/store';
import { Modal, ModalBody, ModalFooter, ModalTitle } from './Modal';
import { supportText } from '../preview/explain-record';
import { spacedTime } from '../preview/format';

const FLOAT_MARGIN_MM = 10;

const time = (s: OrientSlice | undefined) => (s?.time_s == null ? '…' : spacedTime(s.time_s));
const support = (s: OrientSlice | undefined) => (s ? supportText(s.support_g) : '…');
const area = (mm2: number) => `${Math.round(mm2)} mm²`;
const floating = (s: OrientSlice | undefined) => (!s ? '…' : s.floating_mm == null ? '–' : `${s.floating_mm.toFixed(1)} mm`);

export function OrientConfirm() {
  const c = useStore((s) => s.orientConfirm);
  const name = useStore((s) => s.objects.find((o) => o.id === c?.id)?.name ?? '');
  if (!c) return null;
  const close = () => setState({ orientConfirm: null });
  const keep = () => setState((st) => {
    const orientPrompts = { ...st.orientPrompts };
    delete orientPrompts[c.id];
    return { orientConfirm: null, orientPrompts, orientDismissed: [...st.orientDismissed, c.id] };
  });
  const { original: a, standing: b } = c;
  const slower = a?.time_s != null && b?.time_s != null && b.time_s > a.time_s;
  const more = a?.floating_mm != null && b?.floating_mm != null ? b.floating_mm - a.floating_mm : null;
  const advice = more != null && more >= FLOAT_MARGIN_MM ? `Turning it would print ${more.toFixed(0)} mm more in mid-air—better to keep the current orientation.`
    : slower && !(more != null && more <= -FLOAT_MARGIN_MM) ? 'Turning it would take longer to print—better to keep the current orientation.' : null;
  return (
    <Modal size="s" label="Turn this part?" onClose={close}>
      <ModalTitle title={`Turn ${name}?`} onClose={close} />
      <ModalBody>
      <table className="orient-table">
        <thead><tr><th /><th>As loaded</th><th>Turned</th></tr></thead>
        <tbody>
          <tr><td>Time</td><td>{time(a)}</td><td>{time(b)}</td></tr>
          {c.supportOn
            ? <tr><td>Support</td><td>{support(a)}</td><td>{support(b)}</td></tr>
            : <tr><td>Support area</td><td>{area(c.supportArea[0])}</td><td>{area(c.supportArea[1])}</td></tr>}
          <tr><td>Floating</td><td>{floating(a)}</td><td>{floating(b)}</td></tr>
        </tbody>
      </table>
      {c.error ? <p className="modal-error" role="alert">{c.error}</p> : !b ? <p role="status">Slicing both…</p> : advice && <p>{advice}</p>}
      </ModalBody>
      <ModalFooter>
        <button type="button" className={advice ? 'btn-primary' : 'btn'} onClick={keep}>Keep original</button>
        <button type="button" className={advice ? 'btn' : 'btn-primary'} disabled={!b} onClick={() => void import('../plater/orientPrompt').then((m) => m.standUp(c.id))}>Turn</button>
      </ModalFooter>
    </Modal>
  );
}
