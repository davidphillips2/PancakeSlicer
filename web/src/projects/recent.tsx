import type { MenuEntry } from '../components/Menu';
import { showProjects, useProject } from '../flow/project';
import { openProject, useProjects } from './api';
import { edited } from './edited';
import './recent.css';

const SHOWN = 8;

export function useRecentProjects(): MenuEntry[] {
  const list = useProjects(), current = useProject((p) => p.context.id);
  const recent = (list ?? []).filter((p) => p.id !== current).slice(0, SHOWN);
  return [
    ...recent.map((p): MenuEntry => ({ label: p.name, shortcut: edited(p.savedAt), action: () => void openProject(p.id),
      icon: <span className="recent-thumb">{p.thumbnail && p.objects > 0 && <img src={p.thumbnail} alt="" draggable={false} decoding="async" />}</span> })),
    ...(recent.length ? ['sep' as const] : []),
    { label: 'All projects', action: showProjects },
  ];
}
