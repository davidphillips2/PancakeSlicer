import { preferenceText, savePreferences, usePreference } from './saved-preferences';
import { outputKind } from './slice-input';
import { getState } from './state/store';

export type ExportFormat = 'printer' | 'gcode';
const KEY = 'orca.web.export_format';
const chosen = (): ExportFormat => preferenceText(KEY) === 'gcode' ? 'gcode' : 'printer';
export const useExportFormat = () => { usePreference(KEY); return chosen(); };
export const setExportFormat = (next: ExportFormat) => savePreferences({ [KEY]: next });

export const exportKind = (s = getState()) => chosen() === 'gcode' ? 'gcode' : outputKind(s);
