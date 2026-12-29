import { useSyncExternalStore, type ReactNode } from 'react';
import * as THREE from 'three';
import { applyLoadCase, clearMarks, loadsOf, loadsTarget, loadsUi, marksUsed, removePicked, setForce, setLoadsUi, setObjectValues, subscribeLoadsUi, worldForce } from '../plater/loadsTool';
import { heatView } from '../plater/stressHeat';
import { ADAPTIVE, ADAPTIVE_MAX, WALLS } from '../plater/stressLoads';
import { setStressShown, setStressView, useStressShown, useStressView, type StressView } from '../plater/stressOverlay';
import { getState, setState, useStore } from '../state/store';
import { canPreviewStress } from '../stress';
import { infillRuns, stressPlan, stressValues, useStressPreview, wallsRun } from '../stress-preview';
import { Check } from './Check';
import { HeatScale } from './HeatScale';
import { Choice } from './kit';
import { Num } from './Num';

const AXES = ['X', 'Y', 'Z'] as const;
const KINDS = [{ id: 'anchors', label: 'Fixed' }, { id: 'loads', label: 'Load' }] as const;
const EXTRA = [{ id: '0', label: 'Off' }, { id: '2', label: '+2' }, { id: '4', label: '+4' }, { id: '6', label: '+6' }] as const;
const CASES = [{ id: 'auto', label: 'Auto' }, { id: 'cantilever', label: 'Cantilever' }, { id: 'top', label: 'On top' }, { id: 'custom', label: 'Custom' }] as const;

function Row({ label, children }: { label: string; children: ReactNode }) {
  return <div className="strength-row"><span>{label}</span><div className="strength-field">{children}</div></div>;
}

export default function StrengthPanel() {
  const ui = useSyncExternalStore(subscribeLoadsUi, loadsUi), preview = useStressPreview(), shown = useStressShown(), wanted = useStressView();
  useStore((s) => s.objects);
  useStore((s) => s.selected);
  useStore((s) => s.dirty);
  useStore((s) => s.resolved);
  const target = loadsTarget();
  if (!target) return null;
  const { o, inst } = target, plan = stressPlan(stressValues(getState(), o)), used = marksUsed(o), all = loadsOf(o);
  const index = used && ui.picked?.kind === 'loads' ? ui.picked.index : -1, load = all.loads[index];
  const force = load && (ui.turning ? new THREE.Vector3(...ui.turning) : worldForce(o, inst, load.force!));
  const picked = used && !!ui.picked && !!all[ui.picked.kind][ui.picked.index], marks = used && all.anchors.length + all.loads.length > 0;
  const set = (values: Record<string, string>, name: string) => setObjectValues(o, values, name);
  const infill = infillRuns(plan), walls = wallsRun(plan), view = wanted === 'stress' || wanted === 'infill' && infill || wanted === 'walls' && walls ? wanted : heatView(preview.heat, null), strength = preview.state === 'ready' ? preview.heat?.strength : undefined;
  const views: { id: StressView | 'off'; label: string; disabled?: boolean }[] = [{ id: 'off', label: 'Off' }, { id: 'stress', label: 'Stress' }, { id: 'infill', label: 'Infill', disabled: !infill }, { id: 'walls', label: 'Walls', disabled: !walls }];
  const problem = plan.on && plan.low >= plan.high ? 'Densest infill needs to be above the sparse infill density' : plan.walls > 0 && plan.loops < 2 ? 'Extra walls need at least 2 walls'
    : preview.state === 'failed' ? preview.error : walls && preview.state === 'ready' && preview.heat?.noWalls ? `No extra walls: ${preview.heat.noWalls}` : null;
  return (
    <div className="manip-panel strength-panel">
      <div className="manip-title">Strength</div>
      <Row label="Denser infill">
        <Check checked={plan.on} disabled={plan.low <= 0 || plan.low >= 100} aria-label="Denser infill" onCheckedChange={(on) => { set({ [ADAPTIVE]: on ? '1' : '0' }, 'Change denser infill'); setStressView(on ? 'infill' : 'stress'); }} />
        <span className="strength-range">{plan.low}% to</span>
        <Num value={plan.high} digits={0} label="Densest infill" onCommit={(v) => set({ [ADAPTIVE_MAX]: `${Math.min(100, Math.max(1, Math.round(v)))}%` }, 'Change densest infill')} />
        <span>%</span>
      </Row>
      <Row label="Extra walls">
        <Choice label="Extra walls" value={String(plan.walls)} options={EXTRA} onChange={(n) => { set({ [WALLS]: n }, 'Change extra walls'); setStressView(n === '0' ? 'stress' : 'walls'); }} />
      </Row>
      <Row label="Load">
        <Choice label="Load" value={plan.source === 'file' ? undefined : used ? all.preset ?? 'custom' : 'auto'} options={CASES} onChange={(kind) => applyLoadCase(o, inst, kind)} />
      </Row>
      <Row label="Click to mark">
        <Choice label="Click to mark" value={ui.kind} options={KINDS} onChange={(kind) => setLoadsUi({ kind, picked: null })} />
      </Row>
      <Row label="Force N">
        {AXES.map((axis, k) => <Num key={axis} axis={axis} label={`Force ${axis}`} value={force?.getComponent(k)}
          check={(v) => force && force.clone().setComponent(k, v).length() < 1e-3 ? { inline: 'Above 0', detail: 'needs to leave some force' } : undefined}
          onCommit={(v) => { if (force && Math.abs(v - force.getComponent(k)) > 0.004) setForce(o, inst, index, force.clone().setComponent(k, v)); }} />)}
      </Row>
      <Row label="">
        <button type="button" className="btn" disabled={!picked} onClick={removePicked}>Remove</button>
        <button type="button" className="btn" disabled={!marks} onClick={() => clearMarks(o)}>Remove all</button>
      </Row>
      {canPreviewStress() && <>
        <Row label="Show">
          <Choice label="Show" value={shown ? view : 'off'} options={views} onChange={(id) => (id === 'off' ? setStressShown(false) : setStressView(id))} />
        </Row>
        <Row label="">
          <span className="heat-scale" role="status">{problem ? <span className="strength-problem">{problem}</span> : preview.state === 'busy' && !preview.heat ? 'Solving…' : shown && preview.heat ? <HeatScale view={view} plan={plan} /> : null}</span>
        </Row>
        <Row label="Layer strength">
          <span className="strength-share">{strength === undefined ? '–' : `${Math.round(100 * strength)}%`}</span>
        </Row>
      </>}
      <div className="cut-joint-buttons">
        <button type="button" className="btn" disabled={!!o.project} onClick={() => void import('../plater/strengthOrient').then((m) => m.orientForStrength())}>Orient for strength</button>
        <span style={{ flex: 1 }} />
        <button type="button" className="btn primary" onClick={() => setState({ gizmo: 'none' })}>Done</button>
      </div>
    </div>
  );
}
