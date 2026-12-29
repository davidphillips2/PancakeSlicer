import { useDeferredValue, useEffect, useRef, useState } from 'react';
import { currentPage, pages } from '../flow/page';
import { getState, setState, useStore } from '../state/store';
import { loadDesktop, useDesktop } from './desktop';
import type { SettingsCategory } from './open';
import { CATEGORIES, sectionTitle, visibleSections } from './rows';
import { loadServerSettings, useServerSettings } from './server';
import './settings-page.css';

let from: ReturnType<typeof currentPage> = 'prepare';

export default function SettingsPage({ hidden }: { hidden: boolean }) {
  const target = useStore((s) => s.appSettings), server = useServerSettings(), desktop = useDesktop();
  const [typed, setTyped] = useState(''), query = useDeferredValue(typed).trim();
  const pane = useRef<HTMLDivElement>(null), search = useRef<HTMLInputElement>(null);
  const context = { server: server.data, desktop: desktop.settings, access: desktop.access };
  const all = visibleSections(context), categories = CATEGORIES.filter(([id]) => all.some((s) => s.category === id));
  const category = categories.some(([id]) => id === target.category) ? target.category : 'general';
  const sections = query ? visibleSections(context, query) : all.filter((s) => s.category === category);

  useEffect(() => {
    if (hidden) return;
    const previous = pages.get().context.previous;
    if (previous && previous !== 'settings') from = previous;
    void loadServerSettings();
    loadDesktop();
  }, [hidden]);
  useEffect(() => { pane.current?.scrollTo(0, 0); }, [category, query]);
  const ready = server.state !== 'idle' && server.state !== 'loading';
  useEffect(() => {
    if (hidden || !target.focus || !ready) return;
    setTyped('');
    const frame = requestAnimationFrame(() => {
      const row = pane.current?.querySelector<HTMLElement>(`[data-setting="${CSS.escape(target.focus!)}"]`);
      row?.scrollIntoView({ block: 'center' });
      row?.querySelector<HTMLElement>('input, button')?.focus({ preventScroll: true });
    });
    return () => cancelAnimationFrame(frame);
  }, [target.at, hidden, ready]);

  const choose = (next: SettingsCategory) => { setTyped(''); setState({ appSettings: { category: next, at: getState().appSettings.at } }); };
  useEffect(() => {
    if (hidden) return;
    const key = (e: KeyboardEvent) => {
      if (e.defaultPrevented || document.querySelector('.modal, .orca-menu')) return;
      if ((e.ctrlKey || e.metaKey) && !e.altKey && !e.shiftKey && e.key.toLowerCase() === 'f') { e.preventDefault(); search.current?.select(); }
      if (e.key === 'Escape' && !(e.target as Element).closest?.('.as-pane input')) { if (search.current?.value) setTyped(''); else setState({ tab: from === 'projects' ? 'prepare' : from }); }
    };
    window.addEventListener('keydown', key, true);
    return () => window.removeEventListener('keydown', key, true);
  }, [hidden]);
  return <section className="as-page" aria-label="Settings" hidden={hidden}>
    <div className="as-nav">
      <input ref={search} className="text as-search" type="search" placeholder="Search" aria-label="Search all settings" value={typed} onChange={(e) => setTyped(e.target.value)} />
      <nav aria-label="Settings categories">
        {categories.map(([id, label]) => <button key={id} type="button" className="as-category" aria-current={!query && id === category ? 'page' : undefined} onClick={() => choose(id)}>{label}</button>)}
      </nav>
    </div>
    <div className="as-pane" ref={pane} tabIndex={-1}>
      {server.state === 'failed' && <p className="as-failed" role="alert">Couldn't load server settings. {server.error} <button type="button" className="link" onClick={() => void loadServerSettings()}>Try again</button></p>}
      {sections.map((section) => <section key={`${section.category}:${section.title}`} className="as-section">
        <h2>{sectionTitle(section, !!query)}</h2>
        {section.rows.map(({ id, Control }) => <Control key={id} />)}
      </section>)}
      {query && !sections.length && <p className="as-none">No settings match “{query}”</p>}
    </div>
  </section>;
}
