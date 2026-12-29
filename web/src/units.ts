import { useSyncExternalStore } from 'react';
import { observePreference, preferenceText, savePreferences } from './saved-preferences';

export type Units = 'mm' | 'in';
const KEY = 'orca.web.units', INCH = 25.4;
let units: Units = 'mm';
const listeners = new Set<() => void>();
export const currentUnits = () => units;
export const subscribeUnits = (l: () => void) => { listeners.add(l); return () => { listeners.delete(l); }; };
export const useUnits = () => useSyncExternalStore(subscribeUnits, currentUnits);
export const setUnits = (next: Units) => savePreferences({ [KEY]: next });

export const inUnits = (mm: number) => units === 'in' ? mm / INCH : mm;
export const lengthDigits = (mm: number, digits: number) => inUnits(mm).toFixed(units === 'in' ? digits + 1 : digits);
export function volumeText(mm3: number) {
  if (units === 'in') return `${(mm3 / INCH ** 3).toFixed(3)} in³`;
  return mm3 >= 1000 ? `${(mm3 / 1000).toFixed(2)} cm³` : `${mm3.toFixed(1)} mm³`;
}

observePreference(KEY, () => { units = preferenceText(KEY) === 'in' ? 'in' : 'mm'; listeners.forEach((l) => l()); });
