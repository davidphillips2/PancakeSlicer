import { useState, type ReactNode } from 'react';
import { NumberBox } from '../components/Field';
import { dryFilament, type AmsSettings, type AmsUnit } from './connections';
import { Card, ControlRow, SettingRow } from './DeviceRows';
import { feedOf } from './feeds';

type Act = (work: () => Promise<void>) => Promise<boolean>;

const minutes = (n: number) => n >= 60 ? `${Math.floor(n / 60)} h ${n % 60} min` : `${n} min`;

function DryRow({ printer, unit, busy, act }: { printer: string; unit: AmsUnit; busy: boolean; act: Act }) {
  const [temp, setTemp] = useState<number>(), [hours, setHours] = useState<number>();
  const dryer = unit.dryer;
  if (unit.drying) return <ControlRow label="Drying">{() => <span className="device-row-value"><span>{unit.dry_left_min ? `${minutes(unit.dry_left_min)} left` : 'On'}</span>
    {dryer && <button type="button" className="btn" disabled={busy} onClick={() => void act(() => dryFilament(printer, unit.id, 0, 0))}>Stop</button>}</span>}</ControlRow>;
  if (!dryer) return null;
  const heat = Math.min(dryer.max, Math.max(dryer.min, temp ?? dryer.temp)), time = hours ?? dryer.hours;
  return <ControlRow label="Dry">{(id) => <span className="device-row-value device-dry">
    <NumberBox labelledBy={id} label="Drying temperature" value={heat} min={dryer.min} max={dryer.max} unit="°C" readOnly={busy} onCommit={setTemp} />
    <NumberBox labelledBy={id} label="Drying time" value={time} min={1} max={24} unit="h" readOnly={busy} onCommit={setHours} />
    <button type="button" className="btn" disabled={busy} onClick={() => void act(() => dryFilament(printer, unit.id, heat, time))}>Start</button></span>}</ControlRow>;
}

export function AmsSettingsCard({ printer, model, units, settings, offline, busy, stale, staleTag, act }: {
  printer: string; model: string; units: readonly AmsUnit[]; settings: AmsSettings; offline: boolean; busy: boolean; stale: boolean; staleTag?: ReactNode; act: Act;
}) {
  const plain = units.filter((u) => u.kind !== 'ams-ht').length, name = feedOf(model)?.unit ?? 'AMS';
  const nameOf = (u: AmsUnit) => u.kind === 'ams-ht' ? `AMS HT ${u.id - 127}` : plain > 1 ? `${name} ${u.id + 1}` : name;
  const lite = units.length > 0 && units.every((u) => u.kind === 'ams-lite');
  return <Card title="AMS settings" action={staleTag} className={`device-ams-settings${stale ? ' device-stale' : ''}`}>
    {units.map((u) => <div key={u.id}>
      {(u.humidity != null || u.temp != null) && <ControlRow label={nameOf(u)}>{() => <span className="device-row-value">{[u.humidity != null && `${u.humidity}% humidity`, u.temp != null && `${Math.round(u.temp)} °C`].filter(Boolean).join(', ')}</span>}</ControlRow>}
      <DryRow printer={printer} unit={u} busy={busy} act={act} />
    </div>)}
    <SettingRow printer={printer} command={{ control: 'ams_auto_refill' }} label="Auto refill" on={settings.auto_refill} offline={offline} />
    {!lite && <SettingRow printer={printer} command={{ control: 'ams_read_insert' }} label="Read on insert" on={settings.read_insert} offline={offline} />}
    <SettingRow printer={printer} command={{ control: 'ams_read_startup' }} label="Read at startup" on={settings.read_startup} offline={offline} />
    <SettingRow printer={printer} command={{ control: 'ams_remaining' }} label="Track remaining" on={settings.remaining} offline={offline} />
  </Card>;
}
