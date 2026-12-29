import { getState, setState } from '../state/store';

export type SettingsCategory = 'general' | 'slicing' | 'printers' | 'storage' | 'server' | 'desktop' | 'about';

export function openSettings(category?: SettingsCategory, focus?: string) {
  setState({ tab: 'settings', appDialog: null, appSettings: { category: category ?? getState().appSettings.category, focus, at: Date.now() } });
}
