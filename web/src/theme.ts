import { bootShape } from './boot-shape';
import { observePreference, preferenceText, savedPreferencesSnapshot, savePreferences } from './saved-preferences';
export type ThemePref = 'system' | 'light' | 'dark';

export type CanvasPref = 'theme' | 'light' | 'dark';

const KEY = 'orca.web.theme', CANVAS = 'orca.web.canvas';
const media = window.matchMedia('(prefers-color-scheme: dark)');
const listeners = new Set<() => void>();
const read = (saved: string | undefined): ThemePref => saved === 'system' || saved === 'light' ? saved : 'dark';
let pref: ThemePref = read(bootShape()?.theme);
let dark = false;
const readCanvas = (saved: string | undefined): CanvasPref => saved === 'light' || saved === 'dark' ? saved : 'theme';
let canvas: CanvasPref = readCanvas(bootShape()?.canvas);


function apply(changed = false) {
  const next = pref === 'dark' || (pref === 'system' && media.matches);
  document.documentElement.dataset.theme = next ? 'dark' : 'light';
  if (next === dark && !changed) return;
  dark = next;
  listeners.forEach((l) => l());
}

media.addEventListener('change', () => apply());
apply();

export const themePref = () => pref;
export const isDark = () => dark;
export const canvasPref = () => canvas;
export const isCanvasDark = () => canvas === 'theme' ? dark : canvas === 'dark';
export const setCanvasPref = (next: CanvasPref) => savePreferences({[CANVAS]: next});

export function setThemePref(p: ThemePref) {
  pref = p;
  savePreferences({[KEY]: p});
  apply(true);
}

export function subscribeTheme(l: () => void) {
  listeners.add(l);
  return () => void listeners.delete(l);
}

const saved = (key: string, set: (value: string | undefined) => void) => observePreference(key, () => {
  const value = preferenceText(key);
  if (value === undefined && !savedPreferencesSnapshot().hydrated) return;
  set(value);
  apply(true);
});
saved(KEY, (value) => { pref = read(value); });
saved(CANVAS, (value) => {
  canvas = readCanvas(value);
  if (canvas === 'theme') delete document.documentElement.dataset.canvas; else document.documentElement.dataset.canvas = canvas;
});
