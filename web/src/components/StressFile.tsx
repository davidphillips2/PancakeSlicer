import { useEffect, useRef, useState } from 'react';
import type { Config } from '../api/types';
import { DEMO } from '../demo/config';
import { pickFiles } from '../file-picker';
import { setStressShown, stressFits, stressObject, useStressShown } from '../plater/stressOverlay';
import { joinParts } from '../separator';
import { useStore } from '../state/store';
import { attachStress, readsStressFile, STRESS_FILE, stressName, stressQuery, useStressAnswer } from '../stress';
import { Glyph } from './Glyph';
import { Check } from './Check';

export function StressFile({ config, onSet, disabled = false }: { config: Config; onSet(key: string, value: string): void; disabled?: boolean }) {
  const query = stressQuery(config);
  const { field, error } = useStressAnswer(query);
  const shown = useStressShown();
  const object = useStore((s) => { const o = stressObject(s); return o && readsStressFile(s)(o) ? o : null; });
  const [reading, setReading] = useState(false);
  const [refused, setRefused] = useState<string | null>(null);
  const latest = useRef({ onSet, alive: true });
  latest.current.onSet = onSet;
  useEffect(() => { latest.current.alive = true; return () => { latest.current.alive = false; }; }, []);
  const attach = async (file: File) => {
    setReading(true);
    setRefused(null);
    try {
      const value = await attachStress(file, config);
      if (latest.current.alive) latest.current.onSet(STRESS_FILE, value);
    } catch (e) {
      setRefused(e instanceof Error ? e.message : String(e));
    } finally {
      setReading(false);
    }
  };
  const problem = refused ?? error ?? (field && object && !stressFits(field, object) ? "The stress file's size doesn't match this part" : null);
  const name = query && stressName(query.sha256);
  return <>
    <div className="opt-line" data-opt={STRESS_FILE}>
      <span className="opt-label"><span className="opt-label-text">Stress file</span></span>
      <fieldset className="opt-field" disabled={disabled || reading || DEMO}>
        {query ? <>
          <span className="stress-file-name" title={name!}>{name}</span>
          <button type="button" className="icon-btn" aria-label="Clear stress file" title="Clear" onClick={() => { setRefused(null); onSet(STRESS_FILE, ''); }}><Glyph name="close" size={14}/></button>
        </> : <button type="button" className="btn" onClick={() => pickFiles('.frd', (files) => attach(files[0]))}>{reading ? 'Reading…' : 'Attach .frd'}</button>}
      </fieldset>
    </div>
    {query && <>
      <div className="opt-line">
        <span className="opt-label"><span className="opt-label-text">Stress</span></span>
        <span className="opt-field stress-summary" role="status">{field ? joinParts([`${Math.round(field.summary.loaded_pct)}% loaded`, `${field.summary.peak_mpa.toFixed(1)} MPa`]) : error ? '–' : 'Reading…'}</span>
      </div>
      <div className="opt-line is-switch">
        <span className="opt-label"><span className="opt-label-text">Show on part</span></span>
        <span className="opt-field"><Check checked={shown} aria-label="Show stress on part" onCheckedChange={setStressShown} /></span>
      </div>
    </>}
    {problem && <div className="surface-why stress-problem" role="alert">{problem}</div>}
  </>;
}
