import type { ReactNode } from 'react';
import type { PrinterStatus } from './connections';
import type { PrintOption } from './device-controls';
import { Card, SettingRow } from './DeviceRows';

const OPTIONS: [PrintOption, string][] = [['failure', 'Failure check'], ['first_layer', 'First layer check'], ['air_print', 'Air print check'], ['tangle', 'Tangle check'],
  ['nozzle_clump', 'Clump check'], ['plate', 'Plate check'], ['auto_recovery', 'Auto recovery'], ['prompt_sound', 'Sounds'], ['record', 'Record video']];

export function PrintOptionsCard({ printer, options, offline, stale, staleTag }: { printer: string; options: NonNullable<PrinterStatus['options']>; offline: boolean; stale: boolean; staleTag?: ReactNode }) {
  return <Card title="Print options" action={staleTag} className={`device-options${stale ? ' device-stale' : ''}`}>
    {OPTIONS.map(([option, label]) => <SettingRow key={option} printer={printer} command={{ control: 'option', option }} label={label} on={options[option]} offline={offline} />)}
  </Card>;
}
