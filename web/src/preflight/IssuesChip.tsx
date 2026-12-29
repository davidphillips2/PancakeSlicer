import { useEffect, useState, useSyncExternalStore } from 'react';
import { Popover } from 'radix-ui';
import { Glyph } from '../components/Glyph';
import { InLayer } from '../components/PageLayer';
import { objectLabels } from '../plater/object-names';
import { getState, setState, useStore } from '../state/store';
import { dismissIssue, hoverIssue, issuesVersion, plateIssues, subscribeIssues, type Issue } from './issues';
import './preflight.css';

const TITLE: Record<Issue['kind'], string> = {
  bed: 'Off the bed',
  floating: 'Floating above the bed',
  reach: 'Out of nozzle reach',
  overhang: 'Steep overhang, no supports',
  contact: 'Barely touches the bed',
  footprint: 'Tall with a small base',
};

const select = (id: number) => {
  const inst = getState().objects.find((o) => o.id === id)?.instances[0];
  if (inst) setState({ selected: { object: id, instance: inst.id, allInstances: true } });
};

export default function IssuesChip() {
  useSyncExternalStore(subscribeIssues, issuesVersion);
  const names = objectLabels(useStore((s) => s.objects));
  const issues = plateIssues().filter((i) => i.kind !== 'bed');
  const [open, setOpen] = useState(false);
  const any = issues.length > 0;
  useEffect(() => { if (!any) setOpen(false); }, [any]);
  useEffect(() => { if (!open) hoverIssue(null); }, [open]);
  useEffect(() => () => hoverIssue(null), []);
  if (!any) return null;
  return (
    <Popover.Root open={open} onOpenChange={setOpen}>
      <Popover.Trigger asChild><button type="button" className="link issues-chip">{issues.length} issue{issues.length === 1 ? '' : 's'}</button></Popover.Trigger>
      <InLayer portal={Popover.Portal}><Popover.Content className="orca-menu issues-pop" role="dialog" aria-label="Issues" side="bottom" align="start" sideOffset={4} collisionPadding={12}>
        <ul onPointerLeave={() => hoverIssue(null)}>
          {issues.map((i) => (
            <li key={i.key} className="issue-row" onPointerEnter={() => hoverIssue(i.key)} onFocus={() => hoverIssue(i.key)}>
              <button type="button" className="issue-what" onClick={() => select(i.objectId)}>
                <span>{i.title ?? TITLE[i.kind]}</span>
                <span className="issue-name">{names.get(i.objectId)}</span>
              </button>
              {i.fix && <button type="button" className="btn issue-fix" onClick={() => { hoverIssue(null); i.fix?.run(); }}>{i.fix.label}</button>}
              <button type="button" className="icon-btn issue-dismiss" aria-label="Dismiss" onClick={() => dismissIssue(i)}><Glyph name="close" size={14} /></button>
            </li>
          ))}
        </ul>
      </Popover.Content></InLayer>
    </Popover.Root>
  );
}
