import { useEffect, useId, useState, type ReactNode } from 'react';
import { Check } from '../components/Check';
import { Dropdown } from '../components/Dropdown';
import { Glyph } from '../components/Glyph';
import { saveServerSetting, useServerSettings, type SettingValue } from './server';

export function RowFrame({ id, label, note, tone, side, children, plain }: { id: string; label: ReactNode; note?: ReactNode; tone?: 'error' | 'warn'; side?: ReactNode; children: ReactNode; plain?: boolean }) {
  const Label = plain ? 'div' : 'label';
  return <div className="as-row" data-setting={id}>
    <Label className="as-label" {...(plain ? {} : { htmlFor: `setting-${id}` })}>{label}</Label>
    <div className="as-control">{children}</div>
    <div className="as-side">{side}<span className="as-note" data-tone={tone} role={tone === 'error' ? 'alert' : undefined}>{note}</span></div>
  </div>;
}

export function ToggleRow({ id, label, checked, onChange, disabled, ...rest }: { id: string; label: string; checked: boolean; onChange(next: boolean): void; disabled?: boolean; note?: ReactNode; tone?: 'error' | 'warn'; side?: ReactNode }) {
  return <RowFrame id={id} label={label} {...rest}><Check id={`setting-${id}`} checked={checked} disabled={disabled} onCheckedChange={onChange} /></RowFrame>;
}

export function ChoiceRow<T extends string>({ id, label, value, options, onChange, disabled, ...rest }: { id: string; label: string; value: T; options: readonly (readonly [T, string])[]; onChange(next: T): void; disabled?: boolean; note?: ReactNode; tone?: 'error' | 'warn'; side?: ReactNode }) {
  const list = options.some(([v]) => v === value) ? options : [...options, [value, value] as const];
  return <RowFrame id={id} label={label} {...rest}>
    <Dropdown id={`setting-${id}`} className="as-choice" aria-label={label} disabled={disabled} value={value} onValueChange={(next) => onChange(next as T)} options={list.map(([v, text]) => ({ value: v, label: text }))} />
  </RowFrame>;
}

const trimmed = (n: number) => String(Math.round(n * 100) / 100);

export function NumberField({ id, label, value, onCommit, disabled, unit, scale = 1, zero, min, max, step = 1 }: { id: string; label: string; value: number; onCommit(next: number): void; disabled?: boolean; unit?: string; scale?: number; zero?: string; min?: number; max?: number; step?: number }) {
  const shown = zero !== undefined && value === 0 ? '' : trimmed(value / scale);
  const [text, setText] = useState(shown), [problem, setProblem] = useState('');
  const errorId = useId();
  useEffect(() => { setText(shown); setProblem(''); }, [shown]);
  const commit = () => {
    if (text.trim() === shown) return setProblem('');
    if (!text.trim() && zero !== undefined) return onCommit(0);
    const next = Math.round(Number(text) * scale);
    const low = (min ?? -Infinity), high = (max ?? Infinity);
    if (!text.trim() || !Number.isFinite(next)) return setProblem('Enter a number');
    if (next < low || next > high) return setProblem(next < low ? `At least ${trimmed(low / scale)}` : `At most ${trimmed(high / scale)}`);
    setProblem('');
    if (next === value) return setText(shown);
    onCommit(next);
  };
  return <span className="as-number">
    <input id={`setting-${id}`} className="text num" type="number" inputMode="decimal" aria-label={unit ? `${label}, ${unit}` : label} step={step} value={text} placeholder={zero} disabled={disabled}
      aria-invalid={!!problem || undefined} aria-describedby={problem ? errorId : undefined}
      onChange={(e) => { setText(e.target.value); setProblem(''); }} onBlur={commit}
      onKeyDown={(e) => { if (e.key === 'Enter') e.currentTarget.blur(); if (e.key === 'Escape') { setText(shown); setProblem(''); e.stopPropagation(); } }} />
    {problem ? <span className="as-problem" id={errorId} role="alert">{problem}</span> : unit && <span className="as-unit" data-empty={!text.trim() || undefined}>{unit}</span>}
  </span>;
}

export function TextField({ id, label, value, onCommit, disabled, placeholder }: { id: string; label: string; value: string; onCommit(next: string): void; disabled?: boolean; placeholder?: string }) {
  const [text, setText] = useState(value);
  useEffect(() => setText(value), [value]);
  return <input id={`setting-${id}`} className="text as-text" aria-label={label} value={text} placeholder={placeholder} disabled={disabled} spellCheck={false} autoComplete="off"
    onChange={(e) => setText(e.target.value)} onBlur={() => { if (text !== value) onCommit(text); }}
    onKeyDown={(e) => { if (e.key === 'Enter') e.currentTarget.blur(); if (e.key === 'Escape') { setText(value); e.stopPropagation(); } }} />;
}

export interface ServerRowProps {
  setting: string; label: string;
  unit?: string; scale?: number; zero?: string; step?: number; placeholder?: string;
  options?: readonly (readonly [string, string])[];
  on?: SettingValue; off?: SettingValue;
  needs?: string | readonly string[];
}

export function ServerRow({ setting: key, label, unit, scale, zero, step, placeholder, options, on, off, needs }: ServerRowProps) {
  const { data, errors } = useServerSettings();
  const s = data?.settings[key];
  if (!s) return null;
  const save = (value: SettingValue) => void saveServerSetting(key, value);
  const req = needs ? (Array.isArray(needs) ? needs : [needs]) : [];
  const error = errors[key], disabled = s.lockedByEnv || req.some((k) => [false, 'off'].includes(data!.settings[k]?.value as string | boolean));
  const note = error ?? (s.lockedByEnv ? `Set by ${s.lockedBy}` : s.pending ? 'Restart the server to apply' : undefined);
  const tone = error ? 'error' as const : s.pending && !s.lockedByEnv ? 'warn' as const : undefined;
  const reset = <span className="as-reset">{s.source === 'saved' && !s.lockedByEnv && <button type="button" className="reset-icon" aria-label={`Reset ${label} to its default`} onClick={() => void saveServerSetting(key, null)}><Glyph name="undo" /></button>}</span>;
  const frame = { id: key, label, note, tone, side: reset };
  if (on !== undefined && (s.value === on || s.value === off)) return <ToggleRow {...frame} checked={s.value === on} disabled={disabled} onChange={(next) => save(next ? on : off!)} />;
  if (s.kind === 'bool') return <ToggleRow {...frame} checked={s.value === true} disabled={disabled} onChange={save} />;
  if (s.kind === 'choice' && options) return <ChoiceRow {...frame} value={String(s.value)} options={options} disabled={disabled} onChange={save} />;
  if (s.kind === 'int') return <RowFrame {...frame}><NumberField id={key} label={label} value={Number(s.value)} onCommit={save} disabled={disabled} unit={unit} scale={scale} zero={zero} step={step} min={s.min} max={s.max} /></RowFrame>;
  const list = Array.isArray(s.value);
  return <RowFrame {...frame}><TextField id={key} label={label} value={list ? (s.value as string[]).join(', ') : String(s.value)} placeholder={placeholder} disabled={disabled}
    onCommit={(text) => save(list ? text.split(/[\s,]+/).filter(Boolean) : text.trim())} /></RowFrame>;
}
