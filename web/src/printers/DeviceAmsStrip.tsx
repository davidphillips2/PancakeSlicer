import { useMemo, useState, type CSSProperties, type ReactNode } from 'react';
import { Dropdown } from '../components/Dropdown';
import { FILAMENT_PALETTE } from '../components/filament-palette';
import { Skeleton } from '../components/Skeleton';
import { inkOn } from '../components/SlotChip';
import { FilamentColourMenu } from '../profiles/FilamentColourMenu';
import { colourName, EMPTY_SLOT_COLOUR, slotColour } from '../profiles/filament-colour';
import { profileInfo } from '../profiles/view';
import { shownForPrinter } from '../profiles/printer-scope';
import { trayFilament } from '../multinozzle/ams';
import { getState, useStore } from '../state/store';
import { loadFilament, readSpoolTag, setTrayFilament, unloadFilament, type Tray } from './connections';
import { pickSlotFilament, reportedUnits, setupOf } from './device-slots';
import { NozzleBar } from './DeviceSlots';
import { feedOf } from './feeds';
import { materialNote, mismatch, slotOf, trayLibraryFilament, useFilamentType, usePrinterSlots, type SlotReport } from './slots';

interface Choice { key: string; name: string; type: string }
interface Group { key: string; label: string; where(tray: Tray): string; trays: Tray[] }

const BAMBU_MATERIALS = ['PLA', 'PLA-CF', 'PETG', 'PETG-CF', 'ABS', 'ASA', 'TPU', 'PA', 'PA-CF', 'PC', 'PVA', 'HIPS'] as const;
const hexOf = (colour: string) => /^#[0-9a-f]{6}/i.test(colour) ? colour.slice(0, 7).toUpperCase() : undefined;
const normalHex = (colour: string) => /^#?[0-9a-f]{6}$/i.test(colour.trim()) ? `#${colour.trim().replace('#', '').toUpperCase()}` : undefined;
const remainingOf = (tray: Tray) => tray.type && tray.remaining != null && tray.remaining >= 0 ? Math.min(100, Math.round(tray.remaining)) : undefined;
const wideColumns = (sizes: number[]) => { const total = sizes.reduce((a, b) => a + b, 0); return total <= 6 ? Math.max(4, total) : sizes.includes(1) ? 6 : 4; };

function groupsOf(trays: readonly Tray[], model: string): Group[] {
  const feed = feedOf(model), unit = feed?.unit ?? 'AMS', units = new Map<number, Tray[]>();
  for (const tray of trays) if (tray.kind !== 'external') units.set(tray.ams, [...(units.get(tray.ams) ?? []), tray]);
  const externals = trays.filter((t) => t.kind === 'external' && !(feed?.external === 'exclusive' && units.size > 0));
  const plain = [...units.values()].filter((slots) => slots[0].kind !== 'ams-ht').length, sides = externals.length > 1;
  return [...[...units].sort(([a], [b]) => a - b).map(([id, slots]): Group => {
    const name = slots[0].kind === 'ams-ht' ? `AMS HT ${id - 127}` : plain > 1 || sides ? `${unit} ${id + 1}` : unit, feeds = sides ? slots[0].extruder : undefined;
    return { key: `ams${id}`, label: feeds === undefined ? name : `${name} → ${feeds === 0 ? 'Left' : 'Right'}`, where: (t) => slots.length < 2 ? name : name === unit ? `Slot ${t.slot + 1}` : `${name} slot ${t.slot + 1}`, trays: [...slots].sort((a, b) => a.slot - b.slot) };
  }), ...externals.map((tray): Group => {
    const label = !sides ? 'External' : tray.extruder === 0 || (tray.extruder === undefined && tray.id === 254) ? 'Ext L' : 'Ext R';
    return { key: `ext${tray.id}`, label, where: () => label, trays: [tray] };
  })];
}

function Strip({ sizes, children }: { sizes: number[]; children: ReactNode }) {
  return <div className="device-strip" style={{ '--wide': wideColumns(sizes) } as CSSProperties}>{children}</div>;
}

function Tile({ printer, tray, where, slot, colour, name, chosen, selected, select }: { printer: string; tray: Tray; where: string; slot?: number; colour?: string; name?: string; chosen: string; selected: boolean; select(): void }) {
  const type = useFilamentType(printer, chosen, tray.extruder ?? 0), bad = !!name && mismatch(tray.type, type ?? ''), remaining = remainingOf(tray);
  return <button type="button" className="device-tile" aria-pressed={selected} onClick={select}
    aria-label={`${where}, ${tray.type || 'empty'}${name ? `, ${name}` : tray.type ? ', not picked' : ''}${tray.active ? ', in use' : ''}${bad ? ', mismatch' : ''}${remaining != null ? `, ${remaining}% left` : ''}`}>
    <span className="device-tile-row"><span className="device-tile-swatch" data-ink={colour ? inkOn(colour) : undefined} style={{ backgroundColor: colour }}>{slot != null ? slot + 1 : ''}</span>
      <span className="device-tile-type">{tray.type}</span>{tray.active && <span className="device-tile-use">In use</span>}</span>
    <span className="device-tile-name" data-tone={name ? undefined : tray.type ? 'warn' : 'off'}>{name ?? (tray.type ? 'Not picked' : 'Empty')}</span>
    <span className="device-tile-row device-tile-foot">{bad ? <span data-tone="warn">Mismatch</span> : !tray.type && name ? <span data-tone="off">Empty</span> : null}
      {remaining != null && <span className="device-tile-left" data-tone={remaining <= 10 ? 'low' : undefined}>{remaining}%</span>}</span>
    {remaining != null && <span className="device-tile-gauge"><span style={{ width: `${remaining}%` }}/></span>}
  </button>;
}

function SlotBar({ printer, tray, where, slot, report, chosen, choices, busy, idle, taggable, choose, saveTray, load, readTag, unload }: {
  printer: string; tray: Tray; where: string; slot?: number; report?: SlotReport; chosen: string; choices: Choice[]; busy: boolean; idle: boolean; taggable: boolean;
  choose(filament: string): void; saveTray(type: string, colour: string): Promise<boolean>; load(): void; readTag(): void; unload(): void;
}) {
  const mine = choices.find((c) => c.key === chosen), type = useFilamentType(printer, chosen, tray.extruder ?? 0);
  const note = mine ? materialNote(tray.type, mine.name, type) : null, bad = !!mine && mismatch(tray.type, type ?? '');
  const found = useStore((s) => trayLibraryFilament(s, printer, report) ?? ''), match = choices.some((c) => c.key === found) && found !== chosen ? found : '';
  const colour = hexOf(tray.color), remaining = remainingOf(tray);
  const [editing, setEditing] = useState(false);
  const [draftType, setDraftType] = useState(() => tray.type || 'PLA');
  const [draftColour, setDraftColour] = useState(() => colour ?? FILAMENT_PALETTE[0].hex);
  const materials = useMemo(() => {
    const base: string[] = [...BAMBU_MATERIALS];
    if (tray.type && !base.some((m) => m.toUpperCase() === tray.type.toUpperCase())) base.unshift(tray.type);
    return base;
  }, [tray.type]);
  const pickedHex = normalHex(draftColour);
  const toggleEdit = () => {
    if (!editing) {
      setDraftType(tray.type || 'PLA');
      setDraftColour(colour ?? FILAMENT_PALETTE[0].hex);
    }
    setEditing((v) => !v);
  };
  const submitEdit = () => {
    if (!pickedHex || !draftType || busy) return;
    void saveTray(draftType, pickedHex).then((ok) => { if (ok) setEditing(false); });
  };
  return <div className="device-bar" role="group" aria-label={`${where} filament`}>
    <div className="device-bar-row">
      <strong className="device-bar-where">{where}</strong>
      <span className="device-bar-report" title={note ?? undefined}>{note ? <span data-tone="warn">{bad ? `Printer has ${tray.type}, not ${type}` : `${mine!.name} has no material type`}</span>
        : <>{tray.type && colour && <span className="device-bar-chip" style={{ backgroundColor: colour }} aria-hidden="true"/>}
          <span>{tray.type ? [trayFilament(tray), colour && colourName(colour), remaining != null && `${remaining}%`].filter(Boolean).join(', ') : 'Empty'}{tray.active && <>, <span className="status-text" data-tone="printing">in use</span></>}</span></>}</span>
      <span className="device-bar-actions">
        <button type="button" className="btn" disabled={busy} onClick={toggleEdit}>{editing ? 'Cancel' : 'Edit'}</button>
        {tray.kind !== 'external' && <button type="button" className="btn" disabled={busy || !idle || !taggable} onClick={readTag}>Read tag</button>}
        {tray.active ? <button type="button" className="btn" disabled={busy || !idle} onClick={unload}>Unload</button>
          : <button type="button" className="btn" disabled={busy || !idle || !tray.type} onClick={load}>Load</button>}
      </span>
    </div>
    {editing && <div className="device-bar-edit" role="group" aria-label={`Edit ${where}`}>
      <div className="device-bar-edit-row">
        <Dropdown className="combo device-bar-material" value={draftType} disabled={busy} aria-label={`${where} material`}
          options={materials.map((m) => ({ value: m, label: m }))} onValueChange={setDraftType} />
        <input className="text device-bar-hex" aria-label={`${where} HEX color`} aria-invalid={!pickedHex} value={draftColour} maxLength={7} spellCheck={false} disabled={busy}
          onChange={(e) => setDraftColour(e.target.value)} onKeyDown={(e) => { if (e.key === 'Enter') submitEdit(); }} />
        <button type="button" className="btn primary" disabled={busy || !pickedHex || !draftType} onClick={submitEdit}>Save</button>
      </div>
      <div className="device-bar-swatches" role="group" aria-label={`${where} color`}>
        {FILAMENT_PALETTE.map((c) => <button key={c.hex} type="button" className="color-swatch" style={{ backgroundColor: c.hex }}
          aria-label={c.name} aria-pressed={pickedHex === c.hex} disabled={busy} onClick={() => setDraftColour(c.hex)} />)}
      </div>
    </div>}
    <div className="device-bar-row">
      <Dropdown className="combo device-bar-pick" value={chosen} placeholder="Pick a filament…" disabled={busy} aria-label={`Your filament in ${where}`}
        options={[{ value: '', label: 'Pick a filament…' }, ...choices.map((c) => ({ value: c.key, label: c.name, search: `${c.name} ${c.type}` }))]}
        onValueChange={(next) => next !== chosen && choose(next)} />
      <span className="device-bar-colour">{slot != null && <FilamentColourMenu printer={printer} slot={slot}/>}</span>
      <button type="button" className={match && tray.type && (!mine || bad) ? 'btn primary' : 'btn'} disabled={busy || !match} onClick={() => choose(match)}>Match</button>
      <button type="button" className="btn" disabled={busy || !chosen} onClick={() => choose('')}>Clear</button>
    </div>
  </div>;
}

export function AmsCard({ printer, model, trays, busy, idle, act }: { printer: string; model: string; trays: readonly Tray[]; busy: boolean; idle: boolean; act(work: () => Promise<void>): Promise<boolean> }) {
  const reports = usePrinterSlots(printer), stored = useStore((s) => setupOf(s, printer));
  const colours = useStore((s) => (setupOf(s, printer)?.slots ?? []).map((_, i) => slotColour(s, i, printer)).join(',')).split(',');
  const filaments = useStore((s) => s.records.filaments), printers = useStore((s) => s.records.printers), reads = useStore((s) => s.catalogReads);
  const choices = useMemo(() => filaments.filter((f) => !f.archived && (shownForPrinter(getState(), 'filament', f.id, printer) || stored?.slots.some((slot) => slot.filament === f.id))).map((f): Choice => ({ key: f.id, name: f.name, type: profileInfo(getState(), 'filament', f.id).entry?.type ?? '' })).sort((a, b) => a.name.localeCompare(b.name)), [filaments, printers, printer, stored, reads]);
  const [choosing, setChoosing] = useState(false);
  const groups = groupsOf(trays, model), shown = groups.flatMap((g) => g.trays.map((tray) => ({ tray, where: g.where(tray) })));
  const [picked, pick] = useState(() => (shown.find((x) => x.tray.active) ?? shown[0])?.tray.id);
  const current = shown.find((x) => x.tray.id === picked) ?? shown[0];
  const slotAt = (t: Tray) => { const i = stored?.slots.findIndex((x) => x.tray === slotOf(t)) ?? -1; return i >= 0 ? i : undefined; };
  const chosenOf = (t: Tray) => stored?.slots.find((x) => x.tray === slotOf(t))?.filament ?? '';
  const reportOf = (t: Tray) => reports.slots?.slots.find((x) => x.slot === slotOf(t));
  const colourOf = (t: Tray) => { const i = slotAt(t), c = i == null ? (t.type ? hexOf(t.color) : undefined) : colours[i]; return c === EMPTY_SLOT_COLOUR ? undefined : c; };
  const choose = (t: Tray) => (filament: string) => { setChoosing(true); void act(() => pickSlotFilament(printer, slotOf(t), filament, reportedUnits(trays, stored?.nozzles.length ?? 1, feedOf(model)?.maxUnits ?? Infinity), !!reportOf(t)?.spool)).finally(() => setChoosing(false)); };
  const saveTray = (t: Tray) => (type: string, colour: string) => act(async () => { await setTrayFilament(printer, { slot: slotOf(t), type, colour }); });
  const unload = () => { void act(async () => { await unloadFilament(printer); }); };
  const load = (t: Tray) => () => { void act(() => loadFilament(printer, slotOf(t))); };
  const readTag = (t: Tray) => () => { void act(() => readSpoolTag(printer, slotOf(t))); };
  const taggable = (t: Tray) => !trays.some((x) => x.active && (x.extruder === undefined || t.extruder === undefined || x.extruder === t.extruder));
  return <section className="device-card device-ams"><div className="device-slots-head"><h2>AMS & filament</h2><NozzleBar printer={printer}/></div>
    <Strip sizes={groups.map((g) => g.trays.length)}>{groups.map((g) => <div key={g.key} className="device-strip-group" role="group" aria-label={g.label} data-n={g.trays.length} style={{ '--n': Math.min(4, g.trays.length) } as CSSProperties}>
      <span className="device-strip-label">{g.label}</span>
      {g.trays.map((tray) => <Tile key={tray.id} printer={printer} tray={tray} where={g.where(tray)} slot={slotAt(tray)} colour={colourOf(tray)} chosen={chosenOf(tray)} name={choices.find((c) => c.key === chosenOf(tray))?.name}
        selected={tray.id === current?.tray.id} select={() => pick(tray.id)} />)}</div>)}</Strip>
    {current && <SlotBar key={current.tray.id} printer={printer} tray={current.tray} where={current.where} slot={slotAt(current.tray)} report={reportOf(current.tray)} chosen={chosenOf(current.tray)} choices={choices} busy={busy || choosing} idle={idle} taggable={taggable(current.tray)} choose={choose(current.tray)} saveTray={saveTray(current.tray)} load={load(current.tray)} readTag={readTag(current.tray)} unload={unload} />}
  </section>;
}

export function AmsSkeleton({ printer }: { printer: string }) {
  const setup = useStore((s) => setupOf(s, printer)), counts = new Map<string, number>();
  for (const slot of setup?.slots ?? []) { const key = slot.tray?.startsWith('ams') ? slot.tray.split('.')[0] : slot.tray; if (key) counts.set(key, (counts.get(key) ?? 0) + 1); }
  const sizes = counts.size ? [...counts.values()] : [4];
  return <section className="device-card device-ams"><div className="device-slots-head"><h2>AMS & filament</h2><NozzleBar printer={printer}/></div>
    <div role="status" aria-busy="true" aria-label="Checking the AMS…"><Strip sizes={sizes}>{sizes.map((n, g) => <div key={g} className="device-strip-group" data-n={n} style={{ '--n': Math.min(4, n) } as CSSProperties}>
      <span className="device-strip-label"><Skeleton width={48} height={10} style={{ margin: '3px 0' }}/></span>
      {Array.from({ length: n }, (_, i) => <span key={i} className="device-tile"><Skeleton width={40} height={10} style={{ margin: '3px 0 7px' }}/><Skeleton width="80%" height={10}/></span>)}</div>)}</Strip>
      <div className="device-bar">
        <div className="device-bar-row"><strong className="device-bar-where"/><span className="device-bar-report"/></div>
        <div className="device-bar-row"><Dropdown className="combo device-bar-pick" value="" placeholder="Pick a filament…" disabled aria-label="Your filament" options={[]} onValueChange={() => undefined} />
          <span className="device-bar-colour"/><button type="button" className="btn" disabled>Match</button><button type="button" className="btn" disabled>Clear</button></div></div></div>
  </section>;
}
