import { recordOf } from './view';
import { useEffect, useMemo, useRef } from 'react';
import { closeSlideOut, openSlideOutEditor } from '../navigation';
import { getState, useStore, type SlideOutTarget } from '../state/store';
import { ProfileEditor } from './ProfileEditor';
import { draftStorageKey, projectDeltaKey, sharedDraft, updateSharedDraft } from './shared-draft';
import { focusSetting } from './settings-focus';
import './profile-slide-out.css';

export default function ProfileSlideOut() {
  const target = useStore((s) => (s.tab === 'prepare' ? s.slideOut : null));
  const panel = useRef<HTMLElement>(null);
  useEffect(() => { if (target) panel.current?.focus({ preventScroll: true }); }, [target?.at]); // eslint-disable-line react-hooks/exhaustive-deps
  useEffect(() => {
    if (!target) return;
    const key = (e: KeyboardEvent) => {
      if (e.key !== 'Escape' || e.defaultPrevented || (e.target as Element | null)?.closest?.('[role=menu], [role=listbox], [role=dialog], .modal')) return;
      e.preventDefault();
      const field = e.target instanceof HTMLInputElement || e.target instanceof HTMLTextAreaElement ? e.target : null;
      if (field && panel.current?.contains(field)) { field.blur(); return; }
      closeSlideOut();
    };
    window.addEventListener('keydown', key, true);
    return () => window.removeEventListener('keydown', key, true);
  }, [!!target]); // eslint-disable-line react-hooks/exhaustive-deps
  useEffect(() => {
    if (!target?.setting) return;
    const t = setTimeout(() => focusSetting(target.type, target.setting!), 0);
    return () => clearTimeout(t);
  }, [target?.at]); // eslint-disable-line react-hooks/exhaustive-deps
  if (!target) return null;
  return <aside ref={panel} tabIndex={-1} className="profile-slide-out" aria-label="Profile settings">
    <div className="pso-content"><SlideOutEditor key={`${target.type}:${target.key}`} target={target}/></div>
  </aside>;
}

function SlideOutEditor({ target: { type, key, aux } }: { target: SlideOutTarget }) {
  const drafts = useStore((s) => s.libraryDrafts), records = useStore((s) => s.records);
  const printer = useStore((s) => s.printer);
  const deltaKey = useStore((s) => projectDeltaKey(s, type, key));
  const answer = useStore((s) => s.resolved.answer);
  const draft = useMemo(() => sharedDraft(getState(), type, key, deltaKey, drafts[draftStorageKey(type, key, printer)]), [type, key, printer, deltaKey, drafts, records, answer]);
  const source = recordOf(getState(), type, key);
  if (!source) return <div className="pso-missing" role="status">Looks like this profile isn't in your library anymore.</div>;
  return <ProfileEditor type={type} name={key} draft={draft} initialAux={aux} update={updateSharedDraft} onBack={closeSlideOut} onClose={closeSlideOut} onSavedAs={(created) => openSlideOutEditor(type, created)} foldActions
    onRemove={() => void import('./LibraryPage').then((m) => m.removePreset(type, key))}/>;
}
