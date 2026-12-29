import { useRef } from 'react';
import { newProject, saveProject } from '../actions';
import { keepProjectVersion, reloadProject, restoreAndSave, retryProject, saveAsNewProject, showProjects, useProject } from '../flow/project';
import { useLeaseHeld } from '../flow/project-lease';
import { inNoticeLane, useNoticeLane, useTokenAsked } from '../components/Notices';

export function ProjectBanner() {
  const { value, context: now } = useProject();
  const held = useLeaseHeld();
  const stopped = useRef<{ context: typeof now; conflict: boolean } | null>(null);
  if (value === 'failed' || value === 'conflict') stopped.current = { context: now, conflict: value === 'conflict' };
  else if (value !== 'saving') stopped.current = null;
  const token = useTokenAsked();
  const shown = !held && !token && stopped.current?.context.failure?.name !== 'ProjectInterruptedError' ? stopped.current : null;
  const missing = value === 'missing';
  const lane = useNoticeLane(!!shown || missing);
  if (missing) return inNoticeLane(
    <div role="alert" className="toast toast-error">
      <div className="toast-text">Project not found</div>
      <button type="button" className="btn" onClick={showProjects}>Projects</button>
      <button type="button" className="btn" onClick={() => void newProject()}>New project</button>
    </div>, lane);
  if (!shown) return null;
  const { context } = shown, conflict = shown.conflict || /another tab/.test(context.error ?? '');
  return inNoticeLane(
    <div role="alert" className="toast toast-error">
      <div className="toast-text"><div>{conflict && context.failure?.name === 'ProjectConflictError' ? 'Changed in another window' : context.error ?? 'Not saved'}</div></div>
      {context.failure?.kind === 'deleted' && !context.loadError ? <>
        <button type="button" className="btn" onClick={() => void restoreAndSave()}>Restore &amp; save</button>
        <button type="button" className="btn" onClick={() => void saveAsNewProject()}>Save as new</button>
      </> : context.loadError ? <>
        <button type="button" className="btn" onClick={() => void retryProject()}>Retry</button>
        <button type="button" className="btn" onClick={showProjects}>Projects</button>
      </> : conflict ? <>
        <button type="button" className="btn" onClick={() => void reloadProject()}>Reload latest</button>
        <button type="button" className="btn" onClick={() => void keepProjectVersion()}>Keep mine</button>
      </> : <>
        <button type="button" className="btn" onClick={() => void retryProject()}>Retry</button>
        {context.failure?.kind === 'interrupted'
          ? <button type="button" className="btn" onClick={() => void reloadProject()}>Reload saved</button>
          : <button type="button" className="btn" data-output onClick={() => void saveProject()}>Export</button>}
      </>}
    </div>, lane);
}
