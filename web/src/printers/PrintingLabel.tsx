import { openDevice } from '../navigation';
import { useStore } from '../state/store';
import { SEP } from '../separator';
import { statusLine } from './connections';
import { printerModel } from './capabilities';
import { MenuButton, type MenuEntry } from '../components/Menu';
import { useTier } from '../breakpoints';
import { useLayoutEffect, useRef, useState, type CSSProperties } from 'react';
import './printers.css';

const shortName = (model: string) => {
  const words = model.replace(/^bambu\s*lab\s+/i, '').split(/\s+/).filter(Boolean);
  if (words.length > 1 && !/^bambu/i.test(model)) words.shift();
  let at = words.findIndex((w) => /\d/.test(w));
  if (at < 0) at = 0;
  const raw = (words[at] ?? '?').replace(/[^\w.]/g, '');
  const core = !/\d/.test(raw) ? raw.slice(0, 2).toUpperCase() : raw.length > 4 ? raw[0].toUpperCase() + raw.replace(/^\D+/, '') : raw.toUpperCase();
  const suffix = words.slice(at + 1).map((w) => w.replace(/\W/g, '')[0] ?? '').join('');
  return ((core.length + suffix.length > 4 ? core.replace(/^([A-Z])[A-Z]+(?=\d)/, '$1') : core) + suffix).slice(0, 4);
};

const R = 12, C = 2 * Math.PI * R, SIZE = 28, GAP = 4;
type RingState = 'printing' | 'paused' | 'error' | 'done' | 'idle' | 'offline';
interface RingJob { id: string; printer: string; short: string; mark: string; detail: string; ring: RingState; progress: number }

const ORDER: Record<RingState, number> = { printing: 0, paused: 1, error: 2, done: 3, idle: 4, offline: 5 };

const ringState = (online: boolean | undefined, state: string | undefined): RingState => {
  if (!online || state === 'offline' || state === 'connecting') return 'offline';
  if (state === 'printing' || state === 'busy') return 'printing';
  if (state === 'paused') return 'paused';
  if (state === 'failed' || state === 'error') return 'error';
  if (state === 'finished') return 'done';
  return 'idle';
};

export function PrintingLabel() {
  const jobs = useStore((s) => {
    if (!s.printerConnections.enabled) return '[]';
    const list = s.printerConnections.connections.map((c) => {
      const st = s.printerConnections.status[c.printer];
      const model = c.kind.startsWith('bambu') && c.model && c.model !== '?' ? `Bambu Lab ${c.model}` : printerModel(s, c.printer);
      const named = c.name && c.name !== model && c.name !== c.model ? c.name : '';
      const ring = ringState(st?.online, st?.state);
      const progress = ring === 'done' || ring === 'error' ? 1 : ring === 'printing' || ring === 'paused' ? (st?.progress ?? 0) : 0;
      const statusText = st ? statusLine(st) : 'Offline';
      return {
        id: c.id,
        printer: c.printer,
        short: shortName(model || c.name),
        mark: '',
        name: named,
        detail: `${named ? `${named}${SEP}` : ''}${model || c.name}: ${statusText}`,
        ring,
        progress,
      };
    });
    for (const j of list) {
      const same = list.filter((o) => o.short === j.short);
      if (same.length < 2) continue;
      const initials = same.map((o) => o.name[0]?.toUpperCase() ?? '');
      same.forEach((o, i) => { o.mark = initials.every((x, k) => x && initials.indexOf(x) === k) ? initials[i] : String(i + 1); });
    }
    list.sort((a, b) => ORDER[a.ring] - ORDER[b.ring]);
    return JSON.stringify(list.map(({ name: _, ...j }) => j));
  });
  const list = JSON.parse(jobs) as RingJob[];
  const box = useRef<HTMLSpanElement>(null), [fit, setFit] = useState(Infinity), phone = useTier() === 'phone';
  useLayoutEffect(() => {
    const el = box.current;
    if (!el) return;
    const measure = () => setFit(Math.floor((el.clientWidth + GAP) / (SIZE + GAP)));
    measure();
    const observer = new ResizeObserver(measure);
    observer.observe(el);
    return () => observer.disconnect();
  }, [list.length > 0]);
  if (!list.length) return null;
  const compact = list.length > 1 && (phone || fit < 2), shown = compact ? 0 : list.length <= fit ? list.length : fit - 1;
  const items: MenuEntry[] = list.map((j) => ({ label: j.detail, icon: <span className="print-ring print-ring-icon" data-ring={j.ring}><Ring j={j} /></span>, action: () => openDevice(j.printer) }));
  return (
    <span ref={box} className="print-rings" style={{ '--rings': list.length } as CSSProperties}>
      {list.slice(0, shown).map((j) => (
        <button key={j.id} type="button" className="print-ring" data-ring={j.ring} onClick={() => openDevice(j.printer)} aria-label={`${j.detail}. Open Device`} title={j.detail}><Ring j={j} /></button>
      ))}
      {shown < list.length && <MenuButton className="print-ring print-ring-more" label={compact ? `Printers: ${list.length}` : `${list.length - shown} more printers`} items={items} data-ring={compact ? list[0].ring : undefined}>
        {compact ? <Ring j={{ ...list[0], mark: String(list.length) }} /> : <span className="print-ring-name">+{list.length - shown}</span>}
      </MenuButton>}
    </span>
  );
}

function Ring({ j }: { j: RingJob }) {
  return <>
    <svg viewBox="0 0 28 28" aria-hidden="true">
      <circle className="print-ring-track" cx="14" cy="14" r={R} />
      {j.progress > 0 && <circle className="print-ring-done" cx="14" cy="14" r={R} strokeDasharray={C} strokeDashoffset={C * (1 - Math.min(1, Math.max(0, j.progress)))} />}
    </svg>
    <span className="print-ring-name" data-long={j.short.length > 2 || undefined} data-longer={j.short.length > 3 || undefined}>{j.short}</span>
    {j.mark && <span className="print-ring-mark" aria-hidden="true">{j.mark}</span>}
  </>;
}
