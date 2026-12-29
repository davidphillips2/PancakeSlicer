import { useEffect, useMemo, useRef, useState } from 'react';
import { Dropdown } from './Dropdown';
import { ENV_DEFAULTS, MATERIALS, SURFACES, materialOf, surfaceOf, type Surface, type MaterialKey, type SimEnv, type SimInput, type SimResult } from '../preview/physics/sim';
import type { Channel, Finding } from '../preview/physics/advice';
import type { FixOutcome, PhysicsIn, PhysicsOut } from '../preview/physics/physics.worker';
import { physicsColor, type PhysicsColors, type RGB } from '../preview/colors';
import type { PreviewData } from '../preview/data';
import { MoveType } from '../preview/format';
import { effectiveConfig, getState, setOption } from '../state/store';
import { currentPlate } from '../settings/common';
import type { ConfigValue } from '../api/types';

export const CHANNELS: { key: Channel; label: string; title: string; map: 'turbo' | 'inferno'; decimals: number; scale: number; travel?: boolean }[] = [
  { key: 'temp', label: 'Live temperature', title: 'Temperature now (°C)', map: 'turbo', decimals: 0, scale: 1 },
  { key: 'thermal', label: 'Thermal', title: 'Surface under bead (°C)', map: 'turbo', decimals: 0, scale: 1 },
  { key: 'warp', label: 'Warp', title: 'Lift off bed (mm)', map: 'inferno', decimals: 2, scale: 1 },
  { key: 'curl', label: 'Curl', title: 'Edge rise (mm)', map: 'inferno', decimals: 2, scale: 1 },
  { key: 'sag', label: 'Sag', title: 'Droop (mm)', map: 'inferno', decimals: 2, scale: 1 },
  { key: 'lean', label: 'Sway', title: 'Sway under the nozzle (mm)', map: 'inferno', decimals: 2, scale: 1 },
  { key: 'crack', label: 'Layer bond', title: 'Split risk (% of bond)', map: 'inferno', decimals: 0, scale: 100 },
  { key: 'sheen', label: 'Surface', title: 'Gloss (%)', map: 'turbo', decimals: 0, scale: 100 },
  { key: 'flow', label: 'Flow', title: 'Under-extrusion (%)', map: 'inferno', decimals: 0, scale: 100 },
  { key: 'string', label: 'Stringing', title: 'String risk (%)', map: 'inferno', decimals: 0, scale: 100, travel: true },
];

const PLATE_KEYS: Record<string, string> = {
  'Cool Plate': 'cool_plate_temp', 'Engineering Plate': 'eng_plate_temp', 'High Temp Plate': 'hot_plate_temp', 'Textured PEI Plate': 'textured_plate_temp',
  'Supertack Plate': 'supertack_plate_temp', 'Textured Cool Plate': 'textured_cool_plate_temp',
};
const DRAFT_SIDES = [{ value: 0, label: 'Left' }, { value: 90, label: 'Front' }, { value: 180, label: 'Right' }, { value: 270, label: 'Back' }];

function defaults(d: PreviewData): { env: SimEnv; detected: MaterialKey } {
  const s = getState();
  const meta = (d.meta.config ?? {}) as Record<string, string>;
  const configs = [effectiveConfig(s, 'filament', 0), effectiveConfig(s, 'process'), effectiveConfig(s, 'machine')];
  const raw = (k: string): unknown => meta[k] ?? configs.find((c) => c[k] !== undefined)?.[k];
  const num = (k: string) => { const v = raw(k); const x = Number(Array.isArray(v) ? v[0] : String(v ?? '').split(/[,;]/)[0]); return Number.isFinite(x) ? x : NaN; };
  const type = raw('filament_type');
  const material = materialOf(String(Array.isArray(type) ? type[0] : type ?? '').split(/[;,]/)[0]);
  const plate = String(meta.curr_bed_type ?? currentPlate(s) ?? '');
  const bed = num(PLATE_KEYS[plate] ?? 'hot_plate_temp');
  const chamber = num('chamber_temperature');
  const flow = num('filament_max_volumetric_speed');
  const retract = num('filament_retraction_length') > 0 ? num('filament_retraction_length') : num('retraction_length');
  const accel = num('default_acceleration') > 0 ? num('default_acceleration') : num('machine_max_acceleration_extruding');
  const structure = String(raw('printer_structure') ?? '');
  const model = String(raw('printer_model') ?? raw('printer_settings_id') ?? '');
  const slinger = structure === 'i3' || /A1|MK3|MK4|Ender|Neptune|Kobra|Prusa i3/i.test(model) && !/core|X1|P1|H2|Voron|Q1|K1/i.test(model);
  return {
    detected: material,
    env: {
      material, nozzle: null, bed: bed > 0 ? bed : MATERIALS[material].bed, chamber: chamber > 25 ? chamber : 25, draft: 0, draftFrom: 0, draftTemp: 20,
      maxFlow: flow > 0 ? flow : 15, retract: retract > 0 ? retract : 0.8, brim: 0, shield: false, surface: surfaceOf(plate),
      ...ENV_DEFAULTS, kin: slinger ? 'slinger' : 'corexy', accel: accel > 0 ? accel : ENV_DEFAULTS.accel,
    },
  };
}

function extract(d: PreviewData): { input: SimInput; layerZ: Float32Array; transfer: ArrayBuffer[] } {
  const n = d.loaded, st = d.states!;
  const pos = d.pos.slice(0, n * 3);
  const de = new Float32Array(n);
  for (let i = 0; i < d.retractIds.length; ++i) {
    const idx = d.retractIds[i];
    if (idx < n) de[idx] = d.retractDe[i];
  }
  const layer = new Uint32Array(n);
  let top = 0;
  for (let k = 0; k < d.layers.length; ++k) {
    const l = d.layers[k], end = Math.min(n, d.layerEnd[k] ?? n);
    if (l.id > top) top = l.id;
    layer.fill(l.id, l.first, end);
  }
  const state = d.state instanceof Uint32Array ? d.state.slice(0, n) : Uint32Array.from(d.state.subarray(0, n));
  const input: SimInput = {
    n, pos, type: d.type.slice(0, n), role: d.role.slice(0, n), feed: d.feed.slice(0, n), width: d.width.slice(0, n), height: d.height.slice(0, n),
    mm3: d.mm3.slice(0, n), time: d.time.slice(0, n), de, layer, state,
    fan: st.fan.slice(), temp: st.temp.slice(), pa: st.pa.slice(), accel: st.accel.slice(), timed: !!d.sourceUrl, actual: d.actual.length ? d.actual.slice(0, n) : null,
  };
  const layerZ = new Float32Array(top + 1);
  for (const l of d.layers) layerZ[l.id] = l.z;
  const transfer = [pos, input.type, input.role, input.feed, input.width, input.height, input.mm3, input.time, input.de, input.layer, input.state, input.fan, input.temp, input.pa, input.actual]
    .filter((a): a is NonNullable<typeof a> => !!a).map((a) => a.buffer as ArrayBuffer);
  transfer.push(input.accel!.buffer as ArrayBuffer);
  return { input, layerZ, transfer: [...transfer, layerZ.buffer] };
}

const LIVE = new Set<Channel>(['temp', 'warp', 'curl']);

function live(r: SimResult, channel: Channel, cursor: number, out: Float32Array) {
  const tl = r.timeline!, n = out.length;
  const t = tl.tCum[Math.max(1, Math.min(n - 1, cursor))];
  if (channel === 'temp') {
    let f = -1;
    while (f + 1 < tl.frameT.length && tl.frameT[f + 1] <= t) f++;
    const off = f >= 0 ? tl.frameOff[f] : 0, len = f >= 0 ? tl.frameOff[f + 1] - off : 0, ft = f >= 0 ? tl.frameT[f] : -1;
    for (let i = 1; i < n; ++i) {
      const v = tl.vox[i];
      if (v < 0) { out[i] = 0; continue; }
      const age = t - tl.tCum[i];
      const hot = age >= 0 ? tl.tEq[i] + (tl.tExit[i] - tl.tEq[i]) * Math.exp(-age / Math.max(0.05, tl.tau[i])) : tl.tExit[i];
      const base = tl.tCum[i] <= ft && v < len ? tl.frameData[off + v] : tl.tEq[i];
      out[i] = hot > base ? hot : base;
    }
    return;
  }
  const last = tl.ckT.length - 1, nc = tl.ncol;
  let k = -1;
  for (let j = 0; j <= last; ++j) if (tl.ckT[j] <= t) k = j;
  const k1 = Math.min(last, k + 1), t0 = k >= 0 ? tl.ckT[k] : 0, t1 = tl.ckT[k1];
  const u = k1 > k && t1 > t0 ? Math.min(1, Math.max(0, (t - t0) / (t1 - t0))) : 1;
  for (let i = 1; i < n; ++i) {
    const c = tl.colM[i];
    if (c < 0) { out[i] = channel === 'curl' ? r.curl[i] : 0; continue; }
    const w0 = k >= 0 ? tl.ckW[k * nc + c] : 0, w1 = last >= 0 ? tl.ckW[k1 * nc + c] : 0;
    const w = w0 + (w1 - w0) * u, con = last >= 0 ? tl.ckC[k1 * nc + c] : 1;
    if (channel === 'warp') out[i] = con ? w : 0;
    else {
      const fin = last >= 0 && !tl.ckC[last * nc + c] ? tl.ckW[last * nc + c] : 0;
      out[i] = Math.max(0, r.curl[i] - fin) + (con ? 0 : w);
    }
  }
}

function range(d: PreviewData, values: Float32Array, channel: Channel, env: SimEnv): [number, number] {
  if (channel === 'string') return [0, 1];
  if (channel === 'temp') {
    let hi = 0;
    for (let i = 1; i < d.loaded; ++i) if (values[i] > hi) hi = values[i];
    return [Math.min(env.chamber, env.room ?? 22), Math.max(hi, env.chamber + 20)];
  }
  if (channel === 'crack') return [0, 1];
  if (channel === 'flow') return [0, 0.5];
  if (channel === 'warp' || channel === 'sag' || channel === 'curl' || channel === 'lean') {
    let hi = 0;
    for (let i = 1; i < d.loaded; ++i) if (values[i] > hi) hi = values[i];
    return [0, Math.max(0.1, hi)];
  }
  const v: number[] = [];
  const step = Math.max(1, Math.floor(d.loaded / 20000));
  for (let i = 1; i < d.loaded; i += step) if ((d.type[i] & 0x7f) === MoveType.Extrude && values[i] > 0) v.push(values[i]);
  if (!v.length) return [0, 1];
  v.sort((a, b) => a - b);
  const lo = channel === 'thermal' ? Math.min(env.chamber, v[0]) : v[Math.floor(v.length * 0.01)];
  const hi = v[Math.floor(v.length * 0.995)];
  return hi - lo < (channel === 'sheen' ? 0.2 : 10) ? [lo, lo + (channel === 'sheen' ? 0.2 : 10)] : [lo, hi];
}

export interface Physics {
  env: SimEnv;
  detected: MaterialKey;
  setEnv(patch: Partial<SimEnv>): void;
  channel: Channel;
  setChannel(c: Channel): void;
  result: SimResult | null;
  findings: Finding[];
  outcomes: FixOutcome[];
  show: string | null;
  setShow(key: string | null): void;
  busy: boolean;
  colors: PhysicsColors | null;
  scale: [number, number] | null;
  deform: number;
  setDeform(v: number): void;
  shown: SimResult | null;
  setCursor(i: number): void;
  base: SimEnv | null;
}

export function usePhysics(d: PreviewData | null, active: boolean): Physics {
  const [env, setEnvState] = useState<SimEnv | null>(null);
  const [detected, setDetected] = useState<MaterialKey>('PLA');
  const [channel, setChannel] = useState<Channel>('temp');
  const [result, setResult] = useState<SimResult | null>(null);
  const [findings, setFindings] = useState<Finding[]>([]);
  const [outcomes, setOutcomes] = useState<FixOutcome[]>([]);
  const [show, setShow] = useState<string | null>(null);
  const [busy, setBusy] = useState(false);
  const [deform, setDeform] = useState(0);
  const [cursor, setCursor] = useState(0);
  const [base, setBase] = useState<SimEnv | null>(null);
  const worker = useRef<{ w: Worker; data: PreviewData } | null>(null);
  const runId = useRef(0);

  useEffect(() => () => { worker.current?.w.terminate(); worker.current = null; }, []);
  useEffect(() => {
    if (!active || !d?.done || !d.states) return;
    if (worker.current?.data === d) return;
    worker.current?.w.terminate();
    const w = new Worker(new URL('../preview/physics/physics.worker.ts', import.meta.url), { type: 'module' });
    worker.current = { w, data: d };
    w.onmessage = (e: MessageEvent<PhysicsOut>) => {
      const m = e.data;
      if (m.id !== runId.current) return;
      if (m.kind === 'result') { setResult(m.result); setFindings(m.findings); setOutcomes([]); }
      else if (m.kind === 'fix') setOutcomes((o) => [...o, m.outcome]);
      else setBusy(false);
    };
    const x = extract(d);
    w.postMessage({ kind: 'load', input: x.input, layerZ: x.layerZ } satisfies PhysicsIn, x.transfer);
    const def = defaults(d);
    setDetected(def.detected);
    setEnvState(def.env);
    setBase(def.env);
    setShow(null);
  }, [active, d, d?.done]);

  useEffect(() => {
    const w = worker.current;
    if (!w || !env || !active) return;
    const id = ++runId.current;
    setBusy(true);
    setShow(null);
    const t = setTimeout(() => w.w.postMessage({ kind: 'run', id, env } satisfies PhysicsIn), 120);
    return () => clearTimeout(t);
  }, [env, active]);

  const shown = show ? outcomes.find((o) => `${o.finding}:${o.fix}` === show)?.result ?? result : result;
  const ch = CHANNELS.find((c) => c.key === channel)!;
  const isLive = LIVE.has(channel) && !!shown?.timeline;
  const full = useMemo(() => {
    if (!shown) return null;
    if (channel === 'temp') {
      if (!shown.timeline) return shown.thermal;
      const out = new Float32Array(shown.thermal.length);
      for (let i = 1; i < out.length; ++i) out[i] = shown.timeline.tExit[i];
      return out;
    }
    return shown[channel];
  }, [shown, channel]);
  const scale = useMemo(() => (d && full && env ? range(d, full, channel, env) : null), [d, full, channel, env]);
  const liveBuf = useRef<Float32Array | null>(null);
  const values = useMemo(() => {
    if (!shown || !full) return null;
    if (!isLive) return full;
    if (!liveBuf.current || liveBuf.current.length !== full.length) liveBuf.current = new Float32Array(full.length);
    live(shown, channel, cursor, liveBuf.current);
    return liveBuf.current;
  }, [shown, full, isLive, channel, cursor]);
  const colors = useMemo<PhysicsColors | null>(() => values && scale ? { key: `${runId.current}:${show}:${channel}:${scale[0]}:${scale[1]}:${isLive ? cursor : ''}`, values, lo: scale[0], hi: scale[1], map: ch.map, travel: !!ch.travel } : null, [values, scale, channel, ch, show, isLive, cursor]);

  const fallback: SimEnv = { material: 'PLA', nozzle: null, bed: 60, chamber: 25, draft: 0, draftFrom: 0, draftTemp: 20, maxFlow: 15, retract: 0.8, brim: 0, shield: false, surface: 'textured', ...ENV_DEFAULTS };
  return {
    env: env ?? fallback, detected,
    setEnv: (patch) => setEnvState((e) => {
      const next = { ...(e ?? fallback), ...patch };
      if (patch.material && patch.material !== e?.material) {
        next.nozzle = patch.material === detected ? null : MATERIALS[patch.material].tRef;
        next.bed = MATERIALS[patch.material].bed;
      }
      return next;
    }),
    channel, setChannel, result, findings, outcomes, show, setShow, busy, colors, scale, deform, setDeform, shown, setCursor, base,
  };
}

const PRESETS: { key: string; label: string; patch: (b: SimEnv) => Partial<SimEnv> }[] = [
  { key: 'file', label: 'From file', patch: (b) => b },
  { key: 'door', label: 'Open-door draft', patch: () => ({ draft: 3, draftFrom: 90, draftTemp: 14 }) },
  { key: 'aux', label: 'Aux fan blast', patch: () => ({ aux: 1, auxFrom: 180 }) },
  { key: 'chamber', label: 'Heated chamber + RSCS', patch: () => ({ chamber: 55, circ: 1, exhaust: 0 }) },
  { key: 'slinger', label: 'Bed-slinger high accel', patch: () => ({ kin: 'slinger', accel: 12000 }) },
  { key: 'nofan', label: 'No part cooling', patch: () => ({ partFan: 0 }) },
];

const change = (a: string, b: string) => {
  const unit = /\s\D.*$/.exec(a)?.[0];
  return unit && b.endsWith(unit) ? `${a.slice(0, -unit.length)} → ${b}` : `${a} → ${b}`;
};

const css = (c: RGB) => `rgb(${c[0]},${c[1]},${c[2]})`;

function Slider({ label, value, min, max, step, unit, onChange }: { label: string; value: number; min: number; max: number; step: number; unit: string; onChange(v: number): void }) {
  return (
    <label className="ph-slider">
      <span className="ph-slider-k">{label}</span>
      <input type="range" min={min} max={max} step={step} value={value} onChange={(e) => onChange(Number(e.target.value))} />
      <span className="ph-slider-v lg-num">{step < 1 ? value.toFixed(1) : value} {unit}</span>
    </label>
  );
}

function apply(f: Finding, fixId: string) {
  const fix = f.fixes.find((x) => x.id === fixId);
  if (!fix?.edits) return;
  const s = getState();
  for (const e of fix.edits) {
    const cur = effectiveConfig(s, e.type, 0)[e.key];
    const value: ConfigValue = Array.isArray(cur) ? cur.map(() => String(e.value)) : typeof cur === 'number' ? Number(e.value) : String(e.value);
    setOption(e.type, e.key, value, 0);
  }
}

export function PhysicsKey({ p }: { p: Physics }) {
  const [preset, setPreset] = useState('file');
  const ch = CHANNELS.find((c) => c.key === p.channel)!;
  const rows = p.scale ? [0, 0.2, 0.4, 0.6, 0.8, 1].reverse().map((t) => ({ t, v: (p.scale![0] + t * (p.scale![1] - p.scale![0])) * ch.scale })) : [];
  const s = p.result?.stats;
  return (
    <div className="ph">
      <Dropdown className="lg-np-by" aria-label="Physics field" value={p.channel} onValueChange={(v) => p.setChannel(v as Channel)} options={CHANNELS.map((c) => ({ value: c.key, label: c.label }))} />
      <div className="lg-sec">{ch.title}</div>
      <div className="lg-scale">
        {rows.map((r, k) => (
          <div className="lg-row" key={k}><span className="lg-swatch" style={{ background: css(physicsColor(ch.map, r.t)) }} /><span className="lg-num">{r.v.toFixed(ch.decimals)}</span></div>
        ))}
      </div>
      <div className="lg-sec">Conditions</div>
      <div className="ph-env">
        <label className="ph-slider">
          <span className="ph-slider-k">Setup</span>
          <Dropdown className="ph-drop" aria-label="Setup" value={preset} onValueChange={(v) => {
            setPreset(v);
            const b = p.base;
            if (!b) return;
            p.setEnv({ ...b, ...PRESETS.find((x) => x.key === v)!.patch(b) });
          }} options={PRESETS.map((x) => ({ value: x.key, label: x.label }))} />
        </label>
        <label className="ph-slider">
          <span className="ph-slider-k">Material</span>
          <Dropdown className="ph-drop" aria-label="Material" value={p.env.material} onValueChange={(v) => p.setEnv({ material: v as MaterialKey })} options={Object.keys(MATERIALS).map((m) => ({ value: m, label: m }))} />
        </label>
        <Slider label="Bed" value={p.env.bed} min={20} max={120} step={5} unit="°C" onChange={(v) => p.setEnv({ bed: v })} />
        <Slider label="Chamber" value={p.env.chamber} min={15} max={80} step={5} unit="°C" onChange={(v) => p.setEnv({ chamber: v })} />
        <Slider label="Draft" value={p.env.draft} min={0} max={5} step={0.5} unit="m/s" onChange={(v) => p.setEnv({ draft: v })} />
        <label className="ph-slider">
          <span className="ph-slider-k">Draft from</span>
          <Dropdown className="ph-drop" aria-label="Draft from" value={p.env.draftFrom} onValueChange={(v) => p.setEnv({ draftFrom: Number(v) })} options={DRAFT_SIDES} disabled={p.env.draft === 0} />
        </label>
        <Slider label="Draft air" value={p.env.draftTemp} min={0} max={40} step={1} unit="°C" onChange={(v) => p.setEnv({ draftTemp: v })} />
        <label className="ph-slider">
          <span className="ph-slider-k">Bed surface</span>
          <Dropdown className="ph-drop" aria-label="Bed surface" value={p.env.surface} onValueChange={(v) => p.setEnv({ surface: v as Surface })} options={SURFACES.map((x) => ({ value: x.key, label: x.label }))} />
        </label>
      </div>
      <details className="lg-fold ph-fold">
        <summary>Airflow and motion</summary>
        <div className="ph-env">
          <Slider label="Part fan" value={Math.round(p.env.partFan * 100)} min={0} max={100} step={10} unit="%" onChange={(v) => p.setEnv({ partFan: v / 100 })} />
          <Slider label="Aux fan" value={Math.round(p.env.aux * 100)} min={0} max={100} step={10} unit="%" onChange={(v) => p.setEnv({ aux: v / 100 })} />
          <label className="ph-slider">
            <span className="ph-slider-k">Aux from</span>
            <Dropdown className="ph-drop" aria-label="Aux from" value={p.env.auxFrom} onValueChange={(v) => p.setEnv({ auxFrom: Number(v) })} options={DRAFT_SIDES} disabled={p.env.aux === 0} />
          </label>
          <Slider label="Chamber fan" value={Math.round(p.env.circ * 100)} min={0} max={100} step={10} unit="%" onChange={(v) => p.setEnv({ circ: v / 100 })} />
          <Slider label="Exhaust" value={Math.round(p.env.exhaust * 100)} min={0} max={100} step={10} unit="%" onChange={(v) => p.setEnv({ exhaust: v / 100 })} />
          <label className="ph-slider">
            <span className="ph-slider-k">Motion</span>
            <Dropdown className="ph-drop" aria-label="Motion" value={p.env.kin} onValueChange={(v) => p.setEnv({ kin: v as SimEnv['kin'] })} options={[{ value: 'corexy', label: 'CoreXY, fixed bed' }, { value: 'slinger', label: 'Bed-slinger' }]} />
          </label>
          <Slider label="Accel" value={p.env.accel} min={1000} max={20000} step={500} unit="mm/s²" onChange={(v) => p.setEnv({ accel: v })} />
        </div>
      </details>
      <div className="ph-env">
        <label className="ph-slider">
          <span className="ph-slider-k">Deform</span>
          <Dropdown className="ph-drop" aria-label="Deform" value={p.deform} onValueChange={(v) => p.setDeform(Number(v))} options={[{ value: 0, label: 'Off' }, { value: 1, label: '1×' }, { value: 5, label: '5×' }, { value: 20, label: '20×' }]} />
        </label>
      </div>
      <div className="lg-sec">Findings</div>
      {!p.result && <div className="lg-row lg-dim">Simulating…</div>}
      {p.result && !p.findings.length && <div className="lg-row lg-dim">No defects predicted</div>}
      {p.findings.map((f) => (
        <div className="ph-finding" key={f.id}>
          <button type="button" className="ph-title" onClick={() => p.setChannel(f.channel)}>{f.title}</button>
          <div className="ph-where">{f.where}</div>
          {f.fixes.map((fix) => {
            const o = p.outcomes.find((x) => x.finding === f.id && x.fix === fix.id);
            const key = `${f.id}:${fix.id}`;
            return (
              <div className="ph-fix" key={fix.id}>
                <span className="ph-fix-label">{fix.label}</span>
                <span className={o ? (o.better ? 'ph-fix-out good' : 'ph-fix-out') : 'ph-fix-out lg-dim'}>{o ? change(o.before, o.after) : '…'}</span>
                <span className="ph-fix-act">
                  <button type="button" className="btn small" aria-pressed={p.show === key} disabled={!o} onClick={() => { p.setChannel(f.channel); p.setShow(p.show === key ? null : key); }}>{p.show === key ? 'Before' : 'After'}</button>
                  {fix.edits && <button type="button" className="btn small" onClick={() => apply(f, fix.id)}>Apply</button>}
                </span>
              </div>
            );
          })}
        </div>
      ))}
      {s && <div className="lg-perf">{(s.ms / 1000).toFixed(2)} s, {(s.voxels / 1000).toFixed(0)}k cells at {s.dx.toFixed(1)} × {s.dz.toFixed(2)} mm{p.busy ? ', checking fixes' : ''}</div>}
    </div>
  );
}
