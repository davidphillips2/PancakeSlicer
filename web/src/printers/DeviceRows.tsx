import { useId, type ReactNode } from 'react';
import { Check } from '../components/Check';
import { useDeviceControl, type DeviceCommand } from './device-controls';

export function Card({ title, action, className = '', children }: { title: string; action?: ReactNode; className?: string; children: ReactNode }) {
  return <section className={`device-card ${className}`}>{action ? <div className="device-card-head"><h2>{title}</h2>{action}</div> : <h2>{title}</h2>}{children}</section>;
}

export function ControlRow({ label, children }: { label: string; children(labelId: string): ReactNode }) {
  const id = useId();
  return <div className="device-row" role="group" aria-labelledby={id}><span id={id} className="device-row-label">{label}</span>{children(id)}</div>;
}

export const ControlError = ({ error }: { error: string | null }) => error ? <span className="control-error device-control-error" role="status">{error}</span> : null;

export function SettingRow({ printer, command, label, on, offline }: { printer: string; command: DeviceCommand; label: string; on?: boolean; offline: boolean }) {
  const ctl = useDeviceControl(printer, command, on === undefined ? undefined : Number(on));
  if (ctl.value === undefined) return null;
  return <ControlRow label={label}>{(id) => <><Check aria-labelledby={id} checked={ctl.value === 1} disabled={offline} onCheckedChange={(next) => ctl.commit(next ? 1 : 0)} /><ControlError error={ctl.error} /></>}</ControlRow>;
}
