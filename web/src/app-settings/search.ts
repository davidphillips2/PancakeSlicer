import type { Command } from '../commands/registry';
import { openSettings } from './open';
import { CATEGORIES, visibleSections } from './rows';
import { loadServerSettings, serverSettings } from './server';

export async function settingsMatching(query: string): Promise<Command[]> {
  if (query.length < 2) return [];
  if (serverSettings().state === 'idle') await loadServerSettings();
  return visibleSections({ server: serverSettings().data }, query).flatMap((section) => section.rows.map((row): Command => ({
    id: `app.${row.id}`, title: row.label, group: 'Settings', detail: CATEGORIES.find(([id]) => id === section.category)![1],
    keywords: `${section.title} ${row.words ?? ''}`, run: () => openSettings(section.category, row.id),
  })));
}
