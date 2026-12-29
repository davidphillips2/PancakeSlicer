import type { MainTab } from '../state/store';
import { appRoot } from '../app-url';
type PageTab = Exclude<MainTab, 'prepare' | 'preview'>;
export const pageTab = (tab: MainTab): tab is PageTab => tab !== 'prepare' && tab !== 'preview';
export type ProjectRoute = { kind: 'blank' } | { kind: PageTab } | { kind: 'project'; id: string } | { kind: 'missing' };
const hashed = () => location.protocol === 'file:' || import.meta.env.MODE === 'demo';
const routePath = () => location.pathname.startsWith(appRoot) ? location.pathname.slice(appRoot.length - 1) : location.pathname;
const pageHref = (path: string) => appRoot + path.slice(1);
export function currentRoute(): ProjectRoute {
  const path = hashed() ? location.hash.slice(1) || '/' : routePath();
  if (path === '/') return { kind: 'blank' };
  const page = path.replace(/\/$/, '').slice(1);
  if (page === 'projects' || page === 'device' || page === 'library' || page === 'settings') return { kind: page };
  const match = /^\/p\/([^/]+)\/?$/.exec(path);
  if (!match) return { kind: 'missing' };
  try { return { kind: 'project', id: decodeURIComponent(match[1]) }; } catch { return { kind: 'missing' }; }
}
export const routeTab = (route: ProjectRoute): MainTab =>
  route.kind === 'blank' || route.kind === 'project' || route.kind === 'missing' ? 'prepare' : route.kind;
export const urlProject = (): string | null => { const r = currentRoute(); return r.kind === 'project' ? r.id : null; };
export function writeRoute(path: string, replace = false) {
  const href = hashed() ? `#${path}` : pageHref(path);
  const current = hashed() ? location.hash : location.pathname;
  if (href === current) return;
  if (replace) history.replaceState(null, '', href);
  else history.pushState(null, '', href);
}
