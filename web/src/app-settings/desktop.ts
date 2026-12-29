import { useSyncExternalStore } from 'react';

export interface DesktopSettings { closeToTray: boolean; hardwareAcceleration: boolean; openModels: boolean | null; enginePath: string; restart: ('hardwareAcceleration' | 'enginePath')[]; platform: string }
export type DesktopPatch = Partial<Pick<DesktopSettings, 'closeToTray' | 'hardwareAcceleration' | 'openModels' | 'enginePath'>>;
export interface LocalAccess { enabled: boolean; printerControl: boolean; url: string; binaryPath: string }

interface Snapshot { settings?: DesktopSettings; access?: LocalAccess; errors: Record<string, string> }
let snapshot: Snapshot = { errors: {} };
const listeners = new Set<() => void>();
const publish = (patch: Partial<Snapshot>) => { snapshot = { ...snapshot, ...patch }; listeners.forEach((l) => l()); };
export const useDesktop = () => useSyncExternalStore((l) => { listeners.add(l); return () => { listeners.delete(l); }; }, () => snapshot);

const bridge = () => window.orcaDesktop;
export const isDesktop = () => !!bridge();
const message = (e: unknown) => (e instanceof Error ? e.message : String(e)).replace(/^Error invoking remote method '[^']+': (Error: )?/, '');

export function loadDesktop() {
  void bridge()?.settings?.().then((settings) => publish({ settings })).catch(() => {});
  void bridge()?.localAccess?.().then((access) => publish({ access })).catch(() => {});
}

export async function saveDesktop(patch: DesktopPatch) {
  const key = Object.keys(patch)[0], before = snapshot.settings;
  if (!before) return;
  const { [key]: _, ...errors } = snapshot.errors;
  publish({ settings: { ...before, ...patch }, errors });
  try { publish({ settings: await bridge()!.setSettings!(patch) }); }
  catch (e) { publish({ settings: before, errors: { ...errors, [key]: message(e) } }); }
}

export async function chooseEngine() {
  const path = await bridge()?.chooseEngine?.().catch(() => null);
  if (path) await saveDesktop({ enginePath: path });
}

export async function saveAccess(patch: Partial<Pick<LocalAccess, 'enabled' | 'printerControl'>>) {
  const before = snapshot.access;
  if (!before) return;
  const next = { enabled: before.enabled, printerControl: before.printerControl, ...patch };
  publish({ access: { ...before, ...next } });
  try { publish({ access: await bridge()!.setLocalAccess!(next) }); }
  catch { publish({ access: before }); }
}

export const restartApp = () => void bridge()?.restart?.();
