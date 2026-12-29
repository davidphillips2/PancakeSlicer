import { useState, type ReactNode } from 'react';
import { Caret } from '../Caret';
import { RadioGroup, Tabs } from 'radix-ui';
export function Group({children}: {children: ReactNode}) { return <div className="profile-fields">{children}</div>; }
export function Row({label, title, children}: {label: ReactNode; title?: string; children: ReactNode}) { return <div className="profile-field" aria-description={title}><span>{label}</span><span>{children}</span></div>; }
export function Segmented({label, value, options, onChange}: {label: string; value: string; options: {id: string; label: string; disabled?: boolean; reason?: string}[]; onChange(id: string): void}) { return <Tabs.Root value={value} onValueChange={onChange}><Tabs.List className="seg slant-seg" aria-label={label}>{options.map(o => <Tabs.Trigger key={o.id} value={o.id} disabled={o.disabled} aria-description={o.reason}>{o.label}</Tabs.Trigger>)}</Tabs.List></Tabs.Root>; }
export function Choice<T extends string>({label, value, options, onChange, disabled}: {label: string; value: T | undefined; options: readonly {id: T; label: string; disabled?: boolean}[]; onChange(id: T): void; disabled?: boolean}) { return <RadioGroup.Root className="seg choice" aria-label={label} value={value} onValueChange={v => onChange(v as T)} disabled={disabled} orientation="horizontal">{options.map(o => <RadioGroup.Item key={o.id} value={o.id} disabled={o.disabled}>{o.label}</RadioGroup.Item>)}</RadioGroup.Root>; }

const openMore = new Set<string>();
export function More({ id, children }: { id: string; children: ReactNode }) {
  const [open, setOpen] = useState(openMore.has(id));
  return <>
    <button type="button" className="btn-ghost more-toggle" aria-expanded={open} onClick={() => { if (open) openMore.delete(id); else openMore.add(id); setOpen(!open); }}>
      More<Caret dir={open ? 'up' : 'down'} /></button>
    {open && children}
  </>;
}
