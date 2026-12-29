import { useLayoutEffect, useRef, useState, type ReactNode } from 'react';
import { useStore } from '../state/store';
import { HeldText, Skeleton } from './Skeleton';
import { SettingsSkeleton } from './SettingsSkeleton';
import { railLayout, type RailLayout } from './rail-layout';
import { bootNotice, bootPagePrinter, bootShape, statusLineShown, type BootNote } from '../boot-shape';
import { noticeOfWire, ProjectNoticeRow } from './ProjectNotice';
import { printerTrigger } from '../profiles/metadata';
import { urlProject } from '../flow/routes';
import { materialNote } from '../printers/slots';
import { tileGroups, type TileGroup } from './slot-tiles';
import './settings.css';
import './picker/picker.css';
import './menu.css';

const head = (title: string) => <header className="rail-head"><h2 className="rail-title"><span className="rail-fold"><span className="caret"/><span className="rail-title-text">{title}</span></span></h2></header>;
const printerPicker = (lines: { name: string; sub: string } | null) => lines
  ? <span className="pk-trigger dropdown" aria-hidden="true" style={{ flex: '1 1 0' }}><span className="pk-name">{lines.name}</span><span className="pk-sub">{lines.sub}</span></span>
  : <span className="pk-trigger dropdown skel-block" aria-hidden="true" style={{ flex: '1 1 0' }}><HeldText className="pk-name" text="Printer"/><HeldText className="pk-sub" text="0.4 mm"/></span>;
const printerRow = (live: boolean, lines: { name: string; sub: string } | null) => <div className="rail-row rail-printer"><div className="rail-lead"><Skeleton block className="rail-cover"/>{live && <span className="printer-live"><span className="printer-live-text status-text"><Skeleton width={40} style={{ display: 'inline-block' }}/></span></span>}</div><div className="rail-printer-controls">{printerPicker(lines)}</div></div>;
const line = (width: string) => <span className="skel-line" style={{ display: 'inline-block', width }}>{'\u00a0'}</span>;
const tilesFor = (groups: TileGroup[], live: boolean, note: BootNote | undefined) => <>
  <div className="rail-tiles" data-live={live ? '' : undefined}>{groups.map((g, k) => <div key={k} className="rail-tile-group">
    {groups.some((x) => x.label) && <HeldText className="rail-tile-lane" text={g.label || '\u00a0'}/>}
    <div className="rail-tile-row">{g.slots.map((i) => <span key={i} className="rail-tile skel-block" aria-hidden="true"/>)}</div>
  </div>)}</div>
  <div className="rail-slot-edit">
    <div className="rail-edit-row"><Skeleton width={36}/><Skeleton block width={20} height={20}/><Skeleton block height={32}/><span className="rail-tail"><span className="icon-btn rail-act" aria-hidden="true"/></span></div>
    {live && <div className="rail-edit-row rail-slot-printer"><Skeleton width={36}/><span/><span className="rail-slot-report">{line('60%')}{note && <HeldText className="rail-slot-mismatch" text={materialNote(note.tray, note.name, note.type) ?? ''}/>}</span></div>}
  </div>
</>;

const wideRow = <div className="rail-row rail-row-wide"><Skeleton block height={32}/></div>;
function Remembered({ layout, printer, slots }: { layout: RailLayout; printer: ReactNode; slots: ReactNode }) {
  return <>{layout.sections.map((section, i) => (
    <section key={i} className="rail-section" style={{ height: section.height, boxSizing: 'border-box', position: 'relative', flex: 'none' }}>
      {section.rows.map((r, k) => <div key={k} style={{ position: 'absolute', left: 0, right: 0, top: r.top, height: r.height }}>
        {r.head !== undefined ? head(r.head) : r.group === 'printer' ? printer : r.group === 'slots' ? slots : r.group === 'wide' ? wideRow : r.group === 'panel' ? <SettingsSkeleton/> : <div className="rail-row" style={{ height: '100%', boxSizing: 'border-box' }}><span/><Skeleton block height={Math.min(32, Math.max(8, r.height - 12))}/><span/></div>}
      </div>)}
    </section>))}</>;
}

export function SidebarSkeleton() {
  const aside = useRef<HTMLElement>(null), [width, setWidth] = useState<number | null>(null);
  const own = useStore((s) => s.printer), printer = bootPagePrinter() ?? own, record = useStore((s) => s.records.printers.find((p) => p.id === printer)), slots = record?.slots.length;
  const notice = bootNotice(urlProject());
  const live = statusLineShown(useStore((s) => s.printerConnections.enabled));
  const reported = useStore((s) => s.printerConnections.connections.some((c) => c.printer === printer && c.kind === 'bambu-lan'));
  const boot = bootShape(printer || undefined), bootSlots = boot && (slots === undefined || boot.slots.length === slots) ? boot.slots : undefined;
  const pickerLines = boot?.picker && bootSlots ? printerTrigger(boot.picker) : null, count = slots ?? bootSlots?.length ?? 1;
  const setup = record ?? (boot?.picker && { model: boot.picker.model, units: Array.from({ length: Math.ceil(count / 4) }, () => ({ nozzle: 0 })), slots: Array.from({ length: count }, (_, i) => ({ id: '', filament: '', tray: `ams${i >> 2}.${i % 4}` })) });
  useLayoutEffect(() => {
    const el = aside.current;
    if (!el) return;
    setWidth(el.getBoundingClientRect().width);
    const sizes = new ResizeObserver(() => setWidth(el.getBoundingClientRect().width));
    sizes.observe(el);
    return () => sizes.disconnect();
  }, []);
  const slotRows = <>{notice && <ProjectNoticeRow notice={noticeOfWire(notice.offer)}/>}{tilesFor(tileGroups(setup, count, count + (record?.mixes?.length ?? 0)), reported || !!bootSlots?.some((b) => b.report), bootSlots?.[0]?.note)}</>;
  const hint = width === null ? null : railLayout(printer, width, slots);
  return <aside ref={aside} className="sidebar" role="status" aria-label="Loading settings" data-layout={hint ? 'remembered' : 'generic'}>
    {hint ? <Remembered layout={hint} printer={printerRow(live, pickerLines)} slots={<div className="rail-slots" style={{ marginTop: 0 }}>{slotRows}</div>}/> : <>
      <section className="rail-section">{head('Printer')}{printerRow(live, pickerLines)}<div className="rail-slots">{slotRows}</div></section>
      <section className="rail-section process-section">{head('Print settings')}{wideRow}{wideRow}<SettingsSkeleton/></section>
    </>}
  </aside>;
}
