import { Check } from './Check';
import { useEffect, useState } from 'react';
import { loadHead, loadHeadJson, maxSlope, saveUserHead, slopeMap, type Head, type HeadBox } from '../heads';
import { toast } from '../state/store';
import { Modal, ModalBody, ModalFooter, ModalTitle } from './Modal';

const decimal = (n: number) => { const r = Math.round(n * 1e6) / 1e6; return String(r === 0 ? 0 : r); };
function number(text: string) {
  const v = Number(text.trim());
  if (text.trim() === '' || !Number.isFinite(v)) throw new Error('Oops! Enter a number here.');
  return v;
}

type Row = { name: string; v: string[]; ix: boolean; iy: boolean; nozzle: boolean };
const toRow = (b: HeadBox): Row => ({
  name: b.name ?? '', ix: !!b.infinite_x, iy: !!b.infinite_y, nozzle: !!b.nozzle,
  v: [b.min[2], b.max[2], (b.min[0] + b.max[0]) / 2, (b.min[1] + b.max[1]) / 2, (b.max[0] - b.min[0]) / 2, (b.max[1] - b.min[1]) / 2].map(decimal),
});
function toBox(r: Row): HeadBox {
  const [z0, z1, cx, cy, hx, hy] = r.v.map(number);
  if (hx < 0 || hy < 0 || z1 < z0) throw new Error('Half-widths can\'t be negative, and Z max needs to be at least Z min.');
  return { name: r.name, min: [cx - hx, cy - hy, z0], max: [cx + hx, cy + hy, z1], ...(r.ix && { infinite_x: true }), ...(r.iy && { infinite_y: true }), ...(r.nozzle && { nozzle: true }) };
}
type Measured = {
  uniform: boolean;
  angle: string;
  xp: string;
  xn: string;
  yp: string;
  yn: string;
  radius: string;
  gantry: string;
  nozzle: string;
};

const EMPTY_MEASURED: Measured = { uniform: true, angle: '15', xp: '15', xn: '15', yp: '15', yn: '15', radius: '40', gantry: '20', nozzle: '0.5' };

function parseMeasured(m: Measured) {
  const angle = (text: string) => {
    const v = number(text);
    if (v <= 0 || v >= 90) throw new Error('Side angles need to be between 0° and 90°.');
    return v;
  };
  const xp = m.uniform ? angle(m.angle) : angle(m.xp);
  const xn = m.uniform ? xp : angle(m.xn);
  const yp = m.uniform ? xp : angle(m.yp);
  const yn = m.uniform ? xp : angle(m.yn);
  const radius = number(m.radius);
  if (radius <= 0) throw new Error('Envelope radius needs to be greater than 0.');
  const gantry = m.gantry.trim() === '' ? 0 : number(m.gantry);
  if (gantry < 0) throw new Error('Gantry height can\'t be negative.');
  const nozzle = number(m.nozzle);
  if (nozzle <= 0) throw new Error('Nozzle tip radius needs to be greater than 0.');
  if (nozzle > radius) throw new Error('Nozzle tip radius can\'t exceed envelope radius.');
  return { xp, xn, yp, yn, radius, gantry, nozzle };
}

function boxesFromMeasured(m: Measured): { boxes: HeadBox[]; nozzle: number } {
  const v = parseMeasured(m);
  const deg = Math.PI / 180;
  const txp = Math.tan(v.xp * deg), txn = Math.tan(v.xn * deg), typ = Math.tan(v.yp * deg), tyn = Math.tan(v.yn * deg);
  const rawMaxZ = Math.max(v.radius * txp, v.radius * txn, v.radius * typ, v.radius * tyn);
  const maxZ = Math.min(rawMaxZ, Math.max(80, v.gantry));
  const top = Math.max(60, v.gantry > 0 ? v.gantry + 20 : 0, maxZ + 10);
  const boxes: HeadBox[] = [{ name: 'nozzle', min: [-v.nozzle, -v.nozzle, 0], max: [v.nozzle, v.nozzle, top], nozzle: true }];
  const steps = 16;
  const zStart = Math.min(maxZ, Math.max(1, maxZ / steps));
  const n = maxZ > zStart + 1e-6 ? steps : 1;
  for (let i = 0; i < n; i++) {
    const z = n === 1 ? maxZ : zStart + ((maxZ - zStart) * i) / (n - 1);
    const xp = Math.max(v.nozzle, Math.min(v.radius, z / txp));
    const xn = Math.max(v.nozzle, Math.min(v.radius, z / txn));
    const yp = Math.max(v.nozzle, Math.min(v.radius, z / typ));
    const yn = Math.max(v.nozzle, Math.min(v.radius, z / tyn));
    boxes.push({ name: `profile_${i}`, min: [-xn, -yn, z], max: [xp, yp, top] });
  }
  if (v.gantry > 0) boxes.push({ name: 'x_gantry', min: [0, -v.radius, v.gantry], max: [0, v.radius, top], infinite_x: true });
  return { boxes, nozzle: v.nozzle };
}

function deriveMeasured(head: Head, json: Record<string, unknown> | null): Measured {
  const nozzleJson = json?.nozzle && typeof json.nozzle === 'object' ? (json.nozzle as Record<string, unknown>) : null;
  let nozzle = Number(nozzleJson?.tip_flat_radius);
  if (!(nozzle > 0)) {
    const tip = head.boxes.find((b) => b.nozzle && b.min[2] <= 0.01);
    nozzle = tip ? Math.max(Math.abs(tip.min[0]), Math.abs(tip.max[0]), Math.abs(tip.min[1]), Math.abs(tip.max[1])) : 0.5;
    if (!(nozzle > 0)) nozzle = 0.5;
  }
  const finite = head.boxes.filter((b) => !b.infinite_x && !b.infinite_y);
  let radius = 0;
  for (const b of finite) radius = Math.max(radius, Math.abs(b.min[0]), Math.abs(b.max[0]), Math.abs(b.min[1]), Math.abs(b.max[1]));
  if (!(radius > 0)) radius = 40;
  radius = Math.max(nozzle, Math.round(radius * 10) / 10);
  const gantryBoxes = head.boxes.filter((b) => b.infinite_x || b.infinite_y);
  const gantry = gantryBoxes.length ? Math.max(0, Math.round(Math.min(...gantryBoxes.map((b) => b.min[2])) * 10) / 10) : 0;
  const bodyBoxes = finite.filter((b) => !b.nozzle);
  const probe: Head = bodyBoxes.length ? { ...head, margin: 0, lateral_margin: 0, boxes: bodyBoxes } : head;
  const dirAngle = (phi: number) => Math.min(89, Math.max(1, Math.round(((maxSlope(probe, phi, bodyBoxes.length ? 0 : 0.2) * 180) / Math.PI) * 10) / 10));
  const xp = dirAngle(0), xn = dirAngle(Math.PI), yp = dirAngle(Math.PI / 2), yn = dirAngle((3 * Math.PI) / 2);
  const uniform = Math.max(xp, xn, yp, yn) - Math.min(xp, xn, yp, yn) <= 0.1;
  return {
    uniform,
    angle: decimal(Math.min(xp, xn, yp, yn)),
    xp: decimal(xp),
    xn: decimal(xn),
    yp: decimal(yp),
    yn: decimal(yn),
    radius: decimal(radius),
    gantry: decimal(gantry),
    nozzle: decimal(nozzle),
  };
}

const COLUMNS = ['Component', 'Z min (mm)', 'Z max (mm)', 'Center X (mm)', 'Center Y (mm)', 'Half X (mm)', 'Half Y (mm)', 'Infinite X', 'Infinite Y', 'Nozzle'];

const footprint = (b: HeadBox, lateral: number) => {
  const grow = b.nozzle ? 0 : lateral;
  return [b.min[0] - grow, b.min[1] - grow, b.max[0] + grow, b.max[1] + grow];
};
const projection = (b: HeadBox, grow: number, ux: number, uy: number) => {
  const [lx, ly, hx, hy] = footprint(b, grow);
  return (ux >= 0 ? hx : lx) * ux + (uy >= 0 ? hy : ly) * uy;
};

function fromSlopeStar(base: Head, samples: { azimuth: number; slope: number }[], gap: number, date: string): Head {
  for (const s of samples)
    if (!Number.isFinite(s.slope) || s.slope < 0 || s.slope >= Math.PI / 2) throw new Error('Clean slope angles need to be between 0° and 90°.');
  if (!(gap > 0) || !base.boxes.length) throw new Error('Pick a valid base print head and a layer height above 0 first.');
  const out: Head = { ...base, boxes: base.boxes.map((b) => ({ ...b, min: [...b.min] as HeadBox['min'], max: [...b.max] as HeadBox['max'] })) };
  const finite = out.boxes.filter((b) => !b.infinite_x && !b.infinite_y);
  for (const box of finite) {
    let floor = box.min[2];
    for (const s of samples) {
      const p = projection(box, out.lateral_margin, Math.cos(s.azimuth), Math.sin(s.azimuth));
      if (p > 0) floor = Math.max(floor, Math.tan(s.slope) * p - gap + (box.nozzle ? 0 : out.margin));
    }
    box.min[2] = floor;
    box.max[2] = Math.max(box.max[2], floor);
  }
  for (const s of samples) {
    if (maxSlope(out, s.azimuth, gap) <= s.slope) continue;
    const ux = Math.cos(s.azimuth), uy = Math.sin(s.azimuth);
    let binding: HeadBox | null = null, best = Infinity, proj = 0;
    for (const box of finite) {
      const p = projection(box, out.lateral_margin, ux, uy);
      if (p <= 0) continue;
      const limit = (gap + box.min[2] - (box.nozzle ? 0 : out.margin)) / p;
      if (limit < best) { best = limit; binding = box; proj = p; }
    }
    if (!binding) throw new Error('The selected base print head is missing clearance geometry for one of the directions.');
    binding.min[2] = Math.tan(s.slope) * proj - gap + (binding.nozzle ? 0 : out.margin) - 1e-10;
  }
  return { ...out, calibrated: true, provenance: `slope star ${date}, base ${base.id}` };
}

function SlopePlot({ head, gap }: { head: Head | null; gap: number }) {
  const size = 300, c = size / 2, radius = c - 30;
  const slopes = head && gap > 0 ? slopeMap(head, 72, gap) : null;
  const points = slopes?.map((s, i) => {
    const phi = (2 * Math.PI * i) / slopes.length, r = (radius * s) / (Math.PI / 2);
    return `${(c + r * Math.cos(phi)).toFixed(1)},${(c - r * Math.sin(phi)).toFixed(1)}`;
  }).join(' ');
  return (
    <figure className="head-plot">
      <svg viewBox={`0 0 ${size} ${size}`} role="img" aria-label="Clean slope limit by direction">
        {[30, 60, 90].map((a) => <g key={a}><circle cx={c} cy={c} r={(radius * a) / 90} fill="none" className="plot-grid" />
          <text x={c + (radius * a) / 90 + 2} y={c - 2} fontSize="11" fill="currentColor">{a}°</text></g>)}
        <path d={`M ${c - radius} ${c} H ${c + radius} M ${c} ${c - radius} V ${c + radius}`} className="plot-grid" />
        <text x={c + radius - 4} y={c - 16} fontSize="11" fill="currentColor">+X</text>
        <text x={c - radius - 10} y={c - 16} fontSize="11" fill="currentColor">-X</text>
        <text x={c - 8} y={c - radius - 6} fontSize="11" fill="currentColor">+Y</text>
        <text x={c - 8} y={c + radius + 14} fontSize="11" fill="currentColor">-Y</text>
        {points && <polygon points={points} style={{ fill: 'color-mix(in srgb, var(--accent) 18%, transparent)', stroke: 'var(--accent-text)' }} strokeWidth="1.5" />}
        {!slopes && <text x={6} y={16} fontSize="11" fill="currentColor">Enter valid values to preview slope limits.</text>}
      </svg>
      {slopes && <figcaption>Min {((Math.min(...slopes) * 180) / Math.PI).toFixed(1)}°</figcaption>}
    </figure>
  );
}

const SLOPE_STAR_TEXT = `For a head that reaches further on one side. Most printers only need Calibration > Non-planar > Head clearance.
1. Check the head profile and margins on the Head profile tab.
2. Print resources/calib/nonplanar/slope_star.stl at the layer height shown there. Each of its eight wedges climbs in steps of rising slope toward one direction; thin pillars at the head's reach show scuffing.
3. For each direction, counterclockwise from +X, enter the last angle that printed clean, or 0° if none did.
Apply fits the head to these angles; a component shared by several directions can lower the limit in the others. Save it under a new head ID to keep it.`;

export default function HeadDialog({ id, layerHeight, close, onSaved }: { id: string; layerHeight: number; close: () => void; onSaved: (id: string) => void }) {
  const [load, setLoad] = useState<{ state: 'loading' | 'missing' } | { state: 'failed'; error: string } | { state: 'ready' | 'saving'; head: Head; json: Record<string, unknown> }>({ state: 'loading' });
  const base = 'head' in load ? { head: load.head, json: load.json } : load.state === 'loading' ? undefined : null;
  const [rows, setRows] = useState<Row[]>([]);
  const [selected, setSelected] = useState(-1);
  const [fields, setFields] = useState({ id: '', name: '', margin: '', lateral: '', gap: decimal(layerHeight > 0 ? layerHeight : 0.2) });
  const [measured, setMeasured] = useState<Measured>(EMPTY_MEASURED);
  const [measuredError, setMeasuredError] = useState<string | null>(null);
  const [tipFlatRadius, setTipFlatRadius] = useState<number | null>(null);
  const [boxesDirty, setBoxesDirty] = useState(false);
  const [calibrated, setCalibrated] = useState(false);
  const [provenance, setProvenance] = useState('');
  const [page, setPage] = useState(0);
  const [angles, setAngles] = useState<string[]>(Array(8).fill(''));
  useEffect(() => {
    const key = id || 'generic-conservative';
    let live = true;
    setLoad({ state: 'loading' });
    Promise.all([loadHead(key), loadHeadJson(key)]).then(([head, json]) => {
      if (!live) return;
      if (!head || !json) return setLoad({ state: 'missing' });
      setLoad({ state: 'ready', head, json });
      setRows(head.boxes.map(toRow));
      setFields((f) => ({ ...f, id: `${head.id}-user`, name: head.name, margin: decimal(head.margin), lateral: decimal(head.lateral_margin) }));
      setMeasured(deriveMeasured(head, json));
      setMeasuredError(null);
      setTipFlatRadius(null);
      setBoxesDirty(false);
      setCalibrated(head.calibrated);
      setProvenance(head.provenance ?? '');
    }, (e: unknown) => { if (live) setLoad({ state: 'failed', error: e instanceof Error ? e.message : String(e) }); });
    return () => { live = false; };
  }, [id]);
  const field = (k: keyof typeof fields) => (e: React.ChangeEvent<HTMLInputElement>) => {
    setFields({ ...fields, [k]: e.target.value });
    if (k === 'margin' || k === 'lateral') setCalibrated(false);
  };
  const edit = (next: Row[]) => { setRows(next); setBoxesDirty(true); setMeasuredError(null); setCalibrated(false); };
  const editMeasured = (next: Measured) => {
    setMeasured(next);
    setBoxesDirty(false);
    try {
      const built = boxesFromMeasured(next);
      setRows(built.boxes.map(toRow));
      setTipFlatRadius(built.nozzle);
      setMeasuredError(null);
      setCalibrated(false);
    } catch (e) {
      setMeasuredError(e instanceof Error ? e.message : String(e));
    }
  };
  const measuredField = (k: Exclude<keyof Measured, 'uniform'>) => (e: React.ChangeEvent<HTMLInputElement>) =>
    editMeasured({ ...measured, [k]: e.target.value });
  const setUniform = (uniform: boolean) => {
    if (uniform) {
      const vals = [measured.xp, measured.xn, measured.yp, measured.yn].map((v) => Number(v.trim())).filter((v) => Number.isFinite(v) && v > 0 && v < 90);
      const a = vals.length ? decimal(Math.min(...vals)) : measured.angle;
      editMeasured({ ...measured, uniform: true, angle: a });
    } else {
      const a = measured.angle;
      editMeasured({ ...measured, uniform: false, xp: a, xn: a, yp: a, yn: a });
    }
  };
  const readHead = (): Head => {
    const margin = number(fields.margin), lateral = number(fields.lateral);
    if (margin < 0 || lateral < 0) throw new Error('Clearance margins can\'t be negative.');
    return { ...base!.head, id: fields.id, name: fields.name, margin, lateral_margin: lateral, calibrated, provenance, boxes: rows.map(toBox) };
  };
  const readGap = () => { const g = number(fields.gap); if (g <= 0) throw new Error('Layer height needs to be greater than 0.'); return g; };
  const switchPage = (next: number) => {
    if (next === 0 && boxesDirty && base) {
      try {
        setMeasured(deriveMeasured(readHead(), base.json));
        setMeasuredError(null);
        setBoxesDirty(false);
      } catch {
      }
    }
    setPage(next);
  };
  let preview: Head | null = null, gap = 0;
  try { if (base && !(page === 0 && measuredError)) { preview = readHead(); gap = readGap(); } } catch { preview = null; }
  const apply = () => {
    try {
      const date = new Date().toISOString().slice(0, 10);
      const samples = angles.map((a, i) => ({ azimuth: (i * Math.PI) / 4, slope: (number(a) * Math.PI) / 180 }));
      const fitted = fromSlopeStar({ ...readHead(), id: base!.head.id }, samples, readGap(), date);
      setRows(fitted.boxes.map(toRow));
      setBoxesDirty(true);
      setMeasuredError(null);
      setCalibrated(true);
      setProvenance(fitted.provenance ?? '');
      setPage(1);
    } catch (e) {
      toast('couldnt_calibrate_print_head', { detail: e instanceof Error ? e.message : String(e) });
    }
  };
  const save = async () => {
    if (load.state !== 'ready') return;
    setLoad({ ...load, state: 'saving' });
    try {
      if (page === 0 && measuredError) throw new Error(measuredError);
      const head = readHead();
      if (!/^[A-Za-z0-9_-]+$/.test(head.id)) throw new Error('Print head IDs can only use letters, numbers, hyphens (-), and underscores (_).');
      const json: Record<string, unknown> = { ...base!.json, id: head.id, name: head.name, calibrated: head.calibrated, margin: head.margin, lateral_margin: head.lateral_margin, boxes: head.boxes };
      if (tipFlatRadius !== null) {
        const prevNozzle = base!.json.nozzle && typeof base!.json.nozzle === 'object' ? (base!.json.nozzle as Record<string, unknown>) : {};
        json.nozzle = { ...prevNozzle, tip_flat_radius: tipFlatRadius };
      }
      if (head.provenance) json.provenance = head.provenance;
      delete json.side_profile; delete json.side_profile_top; delete json.sides;
      await saveUserHead(json);
      onSaved(head.id);
      close();
    } catch (e) {
      toast('couldnt_save_print_head', { detail: e instanceof Error ? e.message : String(e) });
      setLoad(load);
    }
  };
  return (
    <Modal size="xl" label="Print head" onClose={close}>
      <ModalTitle title="Print head" onClose={close} />
      <ModalBody>
        {base === undefined && <p role="status">Loading head…</p>}
        {load.state === 'missing' && <p role="alert">“{id}” isn't in the print head library—using the safe generic print head instead.</p>}
        {load.state === 'failed' && <p role="alert">Oops! Couldn't load that print head: {load.error}</p>}
        {base && <>
          <div className="head-identity">
            <label className="form-row"><span>ID</span><input className="text" value={fields.id} onChange={field('id')} /></label>
            <label className="form-row"><span>Name</span><input className="text" value={fields.name} onChange={field('name')} /></label>
          </div>
          <span className="seg head-tabs" role="tablist" aria-label="Head">
            {['Angles', 'Components', 'Per-direction fit'].map((p, i) => <button key={p} type="button" role="tab" aria-selected={i === page} aria-checked={i === page} onClick={() => switchPage(i)}>{p}</button>)}
          </span>
          {page === 0 && (
            <div className="modal-split">
              <div className="modal-fields head-fields">
                <label className="modal-check">
                  <Check checked={measured.uniform} onCheckedChange={setUniform} />
                  <span>Uniform angle</span>
                </label>
                {measured.uniform ? (
                  <label className="form-row"><span>Side angle</span><span className="modal-unit"><input className="text num" value={measured.angle} onChange={measuredField('angle')} /><span>°</span></span></label>
                ) : <>
                  <label className="form-row"><span>+X right</span><span className="modal-unit"><input className="text num" value={measured.xp} onChange={measuredField('xp')} /><span>°</span></span></label>
                  <label className="form-row"><span>-X left</span><span className="modal-unit"><input className="text num" value={measured.xn} onChange={measuredField('xn')} /><span>°</span></span></label>
                  <label className="form-row"><span>+Y back</span><span className="modal-unit"><input className="text num" value={measured.yp} onChange={measuredField('yp')} /><span>°</span></span></label>
                  <label className="form-row"><span>-Y front</span><span className="modal-unit"><input className="text num" value={measured.yn} onChange={measuredField('yn')} /><span>°</span></span></label>
                </>}
                <label className="form-row"><span>Envelope radius</span><span className="modal-unit"><input className="text num" value={measured.radius} onChange={measuredField('radius')} /><span>mm</span></span></label>
                <label className="form-row"><span>Gantry height above nozzle</span><span className="modal-unit"><input className="text num" value={measured.gantry} onChange={measuredField('gantry')} /><span>mm</span></span></label>
                <label className="form-row"><span>Nozzle tip radius</span><span className="modal-unit"><input className="text num" value={measured.nozzle} onChange={measuredField('nozzle')} /><span>mm</span></span></label>
                <div className="head-margins">
                  <label className="form-row"><span>Vertical margin</span><span className="modal-unit"><input className="text num" value={fields.margin} onChange={field('margin')} /><span>mm</span></span></label>
                  <label className="form-row"><span>Lateral margin</span><span className="modal-unit"><input className="text num" value={fields.lateral} onChange={field('lateral')} /><span>mm</span></span></label>
                  <label className="form-row"><span>Layer height</span><span className="modal-unit"><input className="text num" value={fields.gap} onChange={field('gap')} /><span>mm</span></span></label>
                </div>
              </div>
              <SlopePlot head={preview} gap={gap} />
            </div>
          )}
          {page === 1 && <>
            <div className="head-boxes">
              <table className="np-table head-grid">
                <thead><tr>{COLUMNS.map((h) => <th key={h}>{h}</th>)}</tr></thead>
                <tbody>{rows.map((r, i) => (
                  <tr key={i} className={i === selected ? 'selected' : ''} onFocus={() => setSelected(i)} onClick={() => setSelected(i)}>
                    <td><input className="cell" aria-label="Component" value={r.name} onChange={(e) => edit(rows.map((x, j) => (j === i ? { ...x, name: e.target.value } : x)))} /></td>
                    {r.v.map((v, k) => <td key={k}><input className="cell num" aria-label={COLUMNS[k + 1]} value={v}
                      onChange={(e) => edit(rows.map((x, j) => (j === i ? { ...x, v: x.v.map((y, m) => (m === k ? e.target.value : y)) } : x)))} /></td>)}
                    {(['ix', 'iy', 'nozzle'] as const).map((k) => <td key={k}><Check aria-label={k} checked={r[k]}
                      onCheckedChange={(next) => edit(rows.map((x, j) => (j === i ? { ...x, [k]: next } : x)))} /></td>)}
                  </tr>
                ))}</tbody>
              </table>
            </div>
            <div className="form-actions">
              <button type="button" className="btn" onClick={() => edit([...rows, { name: 'New component', v: ['0', '10', '0', '0', '0', '0'], ix: false, iy: false, nozzle: false }])}>Add component</button>
              <button type="button" className="btn-ghost" disabled={selected < 0 || selected >= rows.length} onClick={() => { edit(rows.filter((_, j) => j !== selected)); setSelected(-1); }}>Remove component</button>
            </div>
            <div className="modal-split">
              <div className="modal-fields head-fields">
                <label className="form-row"><span>Vertical margin</span><span className="modal-unit"><input id="head-margin" className="text num" value={fields.margin} onChange={field('margin')} /><span>mm</span></span></label>
                <label className="form-row"><span>Lateral margin</span><span className="modal-unit"><input id="head-lateral" className="text num" value={fields.lateral} onChange={field('lateral')} /><span>mm</span></span></label>
                <label className="form-row"><span>Layer height</span><span className="modal-unit"><input id="head-gap" className="text num" value={fields.gap} onChange={field('gap')} /><span>mm</span></span></label>
              </div>
              <SlopePlot head={preview} gap={gap} />
            </div>
          </>}
          {page === 2 && <>
            <p className="ask-message">{SLOPE_STAR_TEXT}</p>
            <table className="np-table head-angles">
              <thead><tr><th>Azimuth</th><th>Last clean angle</th></tr></thead>
              <tbody>{angles.map((a, i) => <tr key={i}><td className="num">{i * 45}°</td>
                <td><input className="cell num" aria-label={`Last clean angle at ${i * 45}°`} value={a} onChange={(e) => setAngles(angles.map((x, j) => (j === i ? e.target.value : x)))} /></td></tr>)}</tbody>
            </table>
            <div className="form-actions"><button type="button" className="btn" onClick={apply}>Apply to components</button></div>
          </>}
        </>}
      </ModalBody>
      <ModalFooter>
        <button type="button" className="btn" onClick={close}>Cancel</button>
        <button type="button" className="btn-primary" disabled={load.state !== 'ready'} onClick={() => void save()}>Save head</button>
      </ModalFooter>
    </Modal>
  );
}
