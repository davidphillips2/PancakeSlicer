import { useCallback, useEffect, useRef, useState, useSyncExternalStore } from 'react';
import { serverUsesAccessTokens } from '../api/client';
import { appUrl } from '../app-url';
import { APP_VERSION, GITHUB_URL, reportProblem, shortSha, useBuildInfo } from '../build-info';
import { cameraPrefsSnapshot, setCameraPrefs, subscribeCamera } from '../camera';
import { writeClipboard } from '../clipboard';
import { confirmDialog, messageDialog } from '../components/Ask';
import { DEMO } from '../demo/config';
import { setExportFormat, useExportFormat } from '../export-format';
import { pickFiles } from '../file-picker';
import { AUTO_SLICE, autoSliceOn } from '../flow/auto-slice';
import { toggleViewOption, useViewOptions, type ViewOptions } from '../plater/viewOptions';
import { savePreferences, usePreference } from '../saved-preferences';
import { setState, toast, useStore } from '../state/store';
import type { OptionMode } from '../options';
import { canvasPref, setCanvasPref, setThemePref, subscribeTheme, themePref } from '../theme';
import { setUnits, useUnits } from '../units';
import { ChoiceRow, NumberField, RowFrame, ToggleRow } from './controls';
import { chooseEngine, restartApp, saveAccess, saveDesktop, useDesktop } from './desktop';
import { clearStorage, importBackup, readHealthNow, readLog, readStorage, saveFrom, useServerSettings, type Health, type Storage, type StorageItem } from './server';

export function Theme() {
  const value = useSyncExternalStore(subscribeTheme, themePref);
  return <ChoiceRow id="theme" label="Theme" value={value} options={[['system', 'System'], ['light', 'Light'], ['dark', 'Dark']]} onChange={setThemePref} />;
}
export function Canvas() {
  const value = useSyncExternalStore(subscribeTheme, canvasPref);
  return <ChoiceRow id="canvas" label="3D background" value={value} options={[['theme', 'Match theme'], ['light', 'Light'], ['dark', 'Dark']]} onChange={setCanvasPref} />;
}
export function UnitsChoice() {
  return <ChoiceRow id="units" label="Measurements" value={useUnits()} options={[['mm', 'Millimeters'], ['in', 'Inches']]} onChange={setUnits} />;
}
const viewToggle = (key: keyof ViewOptions, label: string) => function ViewToggle() {
  return <ToggleRow id={key} label={label} checked={useViewOptions()[key]} onChange={() => toggleViewOption(key)} />;
};
export const Gridlines = viewToggle('gridlines', 'Gridlines');
export const Axes = viewToggle('axes', 'Axes');
export const Navigator = viewToggle('navigator', '3D navigator');
export const Edges = viewToggle('edges', 'Model edges');
export const Outline = viewToggle('outline', 'Selected outline');

const useCameraPrefs = () => useSyncExternalStore(subscribeCamera, cameraPrefsSnapshot);
export function MouseControls() {
  return <ChoiceRow id="mouse" label="Mouse controls" value={useCameraPrefs().style} options={[['default', 'Left drag orbits'], ['touchpad', 'Alt+drag orbits']]} onChange={(style) => setCameraPrefs({ style })} />;
}
export function OrbitSpeed() {
  return <RowFrame id="orbit" label="Orbit speed"><NumberField id="orbit" label="Orbit speed" value={Math.round(useCameraPrefs().orbitMult * 100)} scale={100} step={0.05} min={5} max={200} unit="×" onCommit={(v) => setCameraPrefs({ orbitMult: v / 100 })} /></RowFrame>;
}
export function ZoomToMouse() {
  return <ToggleRow id="zoom-mouse" label="Zoom to the pointer" checked={useCameraPrefs().zoomToMouse} onChange={(zoomToMouse) => setCameraPrefs({ zoomToMouse })} />;
}
export function ReverseZoom() {
  return <ToggleRow id="zoom-reverse" label="Reverse zoom" checked={useCameraPrefs().reverseZoom} onChange={(reverseZoom) => setCameraPrefs({ reverseZoom })} />;
}

export function Detail() {
  const mode = useStore((s) => s.uiMode) as 'simple' | 'advanced' | 'develop';
  return <ChoiceRow id="detail" label="Print settings shown" value={mode} options={[['simple', 'Simple'], ['advanced', 'Advanced'], ['develop', 'Expert']]}
    onChange={(next) => { savePreferences({ 'orca.settings_detail': next }); setState({ uiMode: next as OptionMode }); }} />;
}
export function Developer() {
  return <ToggleRow id="developer" label="Developer mode" checked={useStore((s) => s.developerMode)}
    onChange={(on) => { savePreferences({ 'orca.developer_mode': on ? '1' : '0' }); setState({ developerMode: on }); }} />;
}
export function Mixed() {
  return <ToggleRow id="mixed" label="Mixed filament temperatures" checked={useStore((s) => s.mixedTemperatures)}
    onChange={(on) => { savePreferences({ 'orca.enable_high_low_temp_mixed_printing': on ? '1' : '0' }); setState({ mixedTemperatures: on }); }} />;
}
export function AutoSlice() {
  usePreference(AUTO_SLICE);
  return <ToggleRow id="auto-slice" label="Slice in the background" checked={autoSliceOn()} onChange={(on) => savePreferences({ [AUTO_SLICE]: on ? '1' : '0' })} />;
}
export function ExportFormatChoice() {
  return <ChoiceRow id="export-format" label="Export Bambu plates as" value={useExportFormat()} options={[['printer', '.gcode.3mf'], ['gcode', '.gcode']]} onChange={setExportFormat} />;
}

const UNITS = ['B', 'KB', 'MB', 'GB', 'TB'];
export function sizeText(bytes: number) {
  let value = bytes, unit = 0;
  while (value >= 1000 && unit < UNITS.length - 1) { value /= 1024; unit++; }
  return `${unit < 2 || value >= 100 ? Math.round(value) : value.toFixed(1)} ${UNITS[unit]}`;
}
const STORAGE_NAMES: Record<StorageItem['id'], string> = {
  projects: 'Projects', library: 'Profiles and settings', jobs: 'Finished slices', stage_cache: 'Slicing steps cache', result_cache: 'Sliced results cache', preview_cache: 'Preview cache', uploads: 'Uploaded models cache',
};
const reason = (e: unknown) => (e instanceof Error ? e.message : String(e)).replace(/^Oops! /, '');

export function DiskUse() {
  const [storage, setStorage] = useState<Storage>(), [error, setError] = useState(''), [busy, setBusy] = useState<'' | 'caches' | 'jobs'>('');
  const read = useCallback(() => void readStorage().then((s) => { setStorage(s); setError(''); }, (e) => setError(reason(e))), []);
  useEffect(() => { read(); const timer = window.setInterval(() => { if (!document.hidden) read(); }, 15_000); return () => clearInterval(timer); }, [read]);
  const clear = async (what: 'caches' | 'jobs') => {
    if (what === 'jobs' && !await confirmDialog('Delete finished slices', 'Projects stay. Open plates need slicing again.', ['Delete', 'Cancel'], true)) return;
    setBusy(what);
    try { setStorage(await clearStorage(what)); setError(''); } catch (e) { setError(reason(e)); } finally { setBusy(''); }
  };
  const used = storage?.items.reduce((n, i) => n + i.bytes, 0) ?? 0, cached = storage?.items.some((i) => i.cache && i.bytes > 0);
  return <div className="as-block" data-setting="disk">
    <table className="as-table">
      <tbody>
        {(Object.keys(STORAGE_NAMES) as StorageItem['id'][]).map((id) => {
          const item = storage?.items.find((i) => i.id === id);
          return <tr key={id}><th scope="row">{STORAGE_NAMES[id]}</th><td>{item ? sizeText(item.bytes) : '–'}</td><td>{id === 'jobs' && storage ? `${storage.jobs} ${storage.jobs === 1 ? 'slice' : 'slices'}` : ''}</td></tr>;
        })}
        <tr className="as-total"><th scope="row">Total</th><td>{storage ? sizeText(used) : '–'}</td><td>{storage?.free !== undefined ? `${sizeText(storage.free)} free of ${sizeText(storage.total!)}` : ''}</td></tr>
      </tbody>
    </table>
    <div className="as-actions">
      <button type="button" className="btn" disabled={!cached || !!busy} onClick={() => void clear('caches')}>Clear caches</button>
      <button type="button" className="btn" disabled={!storage?.jobs || !!busy} onClick={() => void clear('jobs')}>Delete finished slices</button>
      <span className="as-note" data-tone="error" role="alert">{error}</span>
    </div>
  </div>;
}

const plural = (n: number, one: string, many = `${one}s`) => `${n} ${n === 1 ? one : many}`;
export function Backup() {
  const [error, setError] = useState(''), [busy, setBusy] = useState(false);
  const restore = async (file: File) => {
    if (!await confirmDialog('Import backup', `${file.name} replaces your settings and any profiles it also contains. Printer access codes aren't in backups.`, ['Import', 'Cancel'])) return;
    setBusy(true);
    try {
      const done = await importBackup(file);
      const parts = [plural(done.profiles, 'profile'), plural(done.settings, 'server setting'), ...(done.printers ? [plural(done.printers, 'printer connection')] : []), ...(done.heads ? [plural(done.heads, 'print head')] : [])];
      await messageDialog('Backup imported', `Imported ${parts.join(', ')}.${done.skipped.length ? `\nSkipped: ${done.skipped.join(', ').replaceAll('_', ' ')}.` : ''}`);
      location.reload();
    } catch (e) { setError(reason(e)); } finally { setBusy(false); }
  };
  return <RowFrame id="backup" label="Settings and profiles" plain note={error} tone="error">
    <span className="as-buttons">
      <button type="button" className="btn" disabled={busy} onClick={() => saveFrom('/api/backup')}>Export</button>
      <button type="button" className="btn" disabled={busy} onClick={() => pickFiles('.zip', (files) => restore(files[0]))}>Import…</button>
    </span>
  </RowFrame>;
}

export function McpConfig() {
  const { access } = useDesktop(), [copied, setCopied] = useState(false);
  const timer = useRef(0);
  useEffect(() => () => clearTimeout(timer.current), []);
  const copy = async () => {
    const server = access ? { command: access.binaryPath, args: ['mcp'] }
      : { command: 'pancake', args: ['mcp', '--url', appUrl('/').replace(/\/$/, '')], ...(serverUsesAccessTokens() ? { env: { PANCAKE_TOKEN: 'YOUR_ACCESS_TOKEN' } } : {}) };
    if (!await writeClipboard(JSON.stringify({ mcpServers: { pancakeslicer: server } }, null, 2))) return void toast('browser_blocked_clipboard_access');
    setCopied(true);
    timer.current = window.setTimeout(() => setCopied(false), 1500);
  };
  return <RowFrame id={access ? 'local-mcp' : 'mcp'} label="MCP client config" plain>
    <button type="button" className="btn as-copy" disabled={access ? !access.enabled || !access.binaryPath : false} onClick={() => void copy()}>{copied ? 'Copied' : 'Copy JSON'}</button>
  </RowFrame>;
}

export function LocalAccessToggle() {
  const { access } = useDesktop();
  return <ToggleRow id="local-access" label="Allow local CLI and MCP" checked={!!access?.enabled} onChange={(enabled) => void saveAccess({ enabled })} />;
}
export function LocalPrinterControl() {
  const { access } = useDesktop();
  return <ToggleRow id="local-print" label="Allow printer control" checked={!!access?.printerControl} disabled={!access?.enabled} onChange={(printerControl) => void saveAccess({ printerControl })} />;
}

export function CloseToTray() {
  const { settings, errors } = useDesktop();
  return <ToggleRow id="tray" label="Close to the tray" checked={!!settings?.closeToTray} note={errors.closeToTray} tone="error" onChange={(closeToTray) => void saveDesktop({ closeToTray })} />;
}
const Restart = () => <button type="button" className="btn as-restart" aria-label="Restart to apply" onClick={restartApp}>Restart</button>;
export function HardwareAcceleration() {
  const { settings, errors } = useDesktop();
  return <ToggleRow id="gpu" label="Hardware acceleration" checked={!!settings?.hardwareAcceleration} note={errors.hardwareAcceleration} tone="error"
    side={settings?.restart.includes('hardwareAcceleration') ? <Restart /> : undefined} onChange={(hardwareAcceleration) => void saveDesktop({ hardwareAcceleration })} />;
}
export function OpenModels() {
  const { settings, errors } = useDesktop();
  return <ToggleRow id="open-models" label="Open STL, 3MF, OBJ and STEP files" checked={!!settings?.openModels} note={errors.openModels} tone="error" onChange={(openModels) => void saveDesktop({ openModels })} />;
}
export function EnginePath() {
  const { settings, errors } = useDesktop(), path = settings?.enginePath ?? '';
  return <RowFrame id="engine" label="Slicing engine" plain note={errors.enginePath} tone="error" side={settings?.restart.includes('enginePath') ? <Restart /> : undefined}>
    <span className="as-path">
      <span className="as-path-name" data-truncated="true" data-full-text={path || undefined}>{path || 'Built in'}</span>
      <button type="button" className="btn" onClick={() => void chooseEngine()}>Choose…</button>
      <button type="button" className="btn" disabled={!path} onClick={() => void saveDesktop({ enginePath: '' })}>Use built in</button>
    </span>
  </RowFrame>;
}

const HEALTH: Record<string, readonly [string, 'online' | 'error' | undefined]> = {
  qualified: ['Working', 'online'], healthy: ['Working', 'online'], unqualified: ['Working, unverified build', undefined], degraded: ['Not working', 'error'], unknown: ['Checking', undefined],
};
function uptime(since: string) {
  const minutes = Math.max(0, Math.floor((Date.now() - Date.parse(since)) / 60_000)), days = Math.floor(minutes / 1440), hours = Math.floor(minutes / 60) % 24;
  return days ? `${plural(days, 'day')} ${plural(hours, 'hour')}` : hours ? `${plural(hours, 'hour')} ${plural(minutes % 60, 'minute')}` : plural(minutes, 'minute');
}
const link = (href: string, text: string) => <a className="link" href={href} target="_blank" rel="noreferrer">{text}</a>;

export function Version() {
  const info = useBuildInfo(), { data } = useServerSettings();
  const [health, setHealth] = useState<Health>(), [down, setDown] = useState(false), [copied, setCopied] = useState(false);
  useEffect(() => {
    const read = () => void readHealthNow().then((h) => { setHealth(h); setDown(false); }, () => setDown(true));
    read();
    const timer = window.setInterval(() => { if (!document.hidden) read(); }, 15_000);
    return () => clearInterval(timer);
  }, []);
  const { about } = info, [state, tone] = down ? HEALTH.degraded : HEALTH[health?.engine_state ?? 'unknown'] ?? HEALTH.unknown;
  const source = (about?.source_configured && about.source_url) || GITHUB_URL;
  const rows: (readonly [string, string])[] = [
    ['PancakeSlicer', `v${APP_VERSION}`],
    ...(about ? [['Build', shortSha(about.revision) ?? ''] as const] : []),
    ...(info.engine ? [['Engine', info.engineSha ? shortSha(info.engineSha)! : info.engine] as const] : []),
    ...(about?.image ? [['Image', about.image] as const] : []),
    ...(data ? [['Server', `${data.server.platform}, ${data.server.cpus} CPUs`] as const, ['Running for', uptime(data.server.started)] as const] : []),
  ];
  const copy = async () => {
    const lines = [...rows, ['Status', state], ['Browser', navigator.userAgent]].map(([k, v]) => `${k}: ${v}`);
    if (!await writeClipboard(lines.join('\n'))) return void toast('browser_blocked_clipboard_access');
    setCopied(true);
    setTimeout(() => setCopied(false), 1500);
  };
  return <div className="as-block" data-setting="version">
    <dl className="as-facts">
      {rows.map(([name, value]) => <div key={name}><dt>{name}</dt><dd>{value}</dd></div>)}
      {!DEMO && <div><dt>Status</dt><dd><span className="status-text" data-tone={tone}>{down ? 'Server unreachable' : state}</span>{health?.reason && health.engine_state === 'degraded' ? <span className="as-reason">{health.reason}</span> : null}</dd></div>}
      <div><dt>Licence</dt><dd className="as-links">{link('https://www.gnu.org/licenses/agpl-3.0.html', about?.license || 'AGPL-3.0')}{link(appUrl('/third-party-licences.txt'), 'Third-party licences')}{link(source.startsWith('/') ? appUrl(source) : source, 'Source code')}</dd></div>
    </dl>
    <div className="as-actions">
      <button type="button" className="btn as-copy" onClick={() => void copy()}>{copied ? 'Copied' : 'Copy details'}</button>
      <button type="button" className="btn" onClick={reportProblem}>Report a problem…</button>
    </div>
  </div>;
}

export function ServerLog() {
  const [text, setText] = useState<string>(), [error, setError] = useState('');
  const view = useRef<HTMLPreElement>(null), follow = useRef(true);
  const read = useCallback(() => void readLog(500).then((t) => { setText(t); setError(''); }, (e) => setError(reason(e))), []);
  useEffect(() => { read(); const timer = window.setInterval(() => { if (!document.hidden && follow.current) read(); }, 5000); return () => clearInterval(timer); }, [read]);
  useEffect(() => { if (view.current && follow.current) view.current.scrollTop = view.current.scrollHeight; }, [text]);
  return <div className="as-block" data-setting="log">
    <pre ref={view} className="as-log" tabIndex={0} aria-label="Server log" onScroll={(e) => { const el = e.currentTarget; follow.current = el.scrollHeight - el.scrollTop - el.clientHeight < 24; }}>{error || text}</pre>
    <div className="as-actions">
      <button type="button" className="btn" disabled={!!error} onClick={() => saveFrom('/api/logs?download=1')}>Download log</button>
    </div>
  </div>;
}
