import { execFile } from 'node:child_process';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { promisify } from 'node:util';

const run = promisify(execFile);

export interface SavedSettings { closeToTray: boolean; hardwareAcceleration: boolean; enginePath: string }
const DEFAULTS: SavedSettings = { closeToTray: false, hardwareAcceleration: true, enginePath: '' };

export function loadSettings(file: string): SavedSettings {
  try {
    const saved = JSON.parse(fs.readFileSync(file, 'utf8')) as Partial<Record<keyof SavedSettings, unknown>>;
    return {
      closeToTray: typeof saved.closeToTray === 'boolean' ? saved.closeToTray : DEFAULTS.closeToTray,
      hardwareAcceleration: typeof saved.hardwareAcceleration === 'boolean' ? saved.hardwareAcceleration : DEFAULTS.hardwareAcceleration,
      enginePath: typeof saved.enginePath === 'string' ? saved.enginePath : DEFAULTS.enginePath,
    };
  } catch { return { ...DEFAULTS }; }
}

export function saveSettings(file: string, settings: SavedSettings) {
  const tmp = `${file}.${process.pid}.tmp`;
  fs.mkdirSync(path.dirname(file), { recursive: true });
  fs.writeFileSync(tmp, JSON.stringify(settings, null, 2) + '\n', { mode: 0o600 });
  fs.renameSync(tmp, file);
}

export async function checkEngine(file: string, env: NodeJS.ProcessEnv) {
  if (!path.isAbsolute(file) || !fs.statSync(file, { throwIfNoEntry: false })?.isFile()) throw new Error('That file is missing.');
  const output = await run(file, ['--help'], { env, timeout: 15_000, windowsHide: true }).then((r) => r.stdout + r.stderr, (e: { stdout?: string; stderr?: string }) => `${e.stdout ?? ''}${e.stderr ?? ''}`);
  if (!output.includes('nonplanar_slice_tool')) throw new Error("That file isn't a PancakeSlicer engine.");
}

const EXTENSIONS = ['stl', '3mf', 'obj', 'step', 'stp'];
const MIME_TYPES = ['model/stl', 'model/3mf', 'application/vnd.ms-package.3dmanufacturing-3dmodel+xml', 'model/obj', 'model/step', 'model/step+xml'];
const DESKTOP_FILE = 'pancakeslicer-models.desktop';
const PROG_ID = 'PancakeSlicer.Model';
const CLASSES = 'HKCU\\Software\\Classes';

const dataHome = () => process.env.XDG_DATA_HOME || path.join(os.homedir(), '.local', 'share');
const configHome = () => process.env.XDG_CONFIG_HOME || path.join(os.homedir(), '.config');
const reg = (...args: string[]) => run('reg', args, { windowsHide: true });
const readDefault = async (key: string, name?: string) => {
  const output = await reg('query', key, ...(name ? ['/v', name] : ['/ve'])).then((r) => r.stdout, () => '');
  return /REG_SZ\s+(\S.*?)\s*$/m.exec(output)?.[1];
};

export async function opensModels(): Promise<boolean | null> {
  if (process.platform === 'linux') return run('xdg-mime', ['query', 'default', MIME_TYPES[0]]).then((r) => r.stdout.trim() === DESKTOP_FILE, () => null);
  if (process.platform === 'win32') return await readDefault(`${CLASSES}\\.${EXTENSIONS[0]}`) === PROG_ID;
  return null;
}

function forgetLinuxDefaults() {
  const list = path.join(configHome(), 'mimeapps.list');
  if (!fs.existsSync(list)) return;
  const kept = fs.readFileSync(list, 'utf8').split('\n').flatMap((line) => {
    const at = line.indexOf('=');
    if (at < 0 || !line.includes(DESKTOP_FILE)) return [line];
    const apps = line.slice(at + 1).split(';').filter((app) => app && app !== DESKTOP_FILE);
    return apps.length ? [`${line.slice(0, at)}=${apps.join(';')}${line.trimEnd().endsWith(';') ? ';' : ''}`] : [];
  });
  fs.writeFileSync(`${list}.pancakeslicer`, kept.join('\n'), { mode: fs.statSync(list).mode });
  fs.renameSync(`${list}.pancakeslicer`, list);
}

export async function openModels(on: boolean, executable: string) {
  if (process.platform === 'linux') {
    const file = path.join(dataHome(), 'applications', DESKTOP_FILE);
    if (!on) {
      forgetLinuxDefaults();
      fs.rmSync(file, { force: true });
      return;
    }
    const quoted = `"${executable.replace(/["`$\\]/g, '\\$&').replaceAll('%', '%%')}"`;
    fs.mkdirSync(path.dirname(file), { recursive: true });
    fs.writeFileSync(file, `[Desktop Entry]\nType=Application\nName=PancakeSlicer\nIcon=pancakeslicer\nExec=${quoted} %F\nNoDisplay=true\nMimeType=${MIME_TYPES.join(';')};\n`);
    await run('xdg-mime', ['default', DESKTOP_FILE, ...MIME_TYPES]);
    return;
  }
  if (process.platform !== 'win32') return;
  const own = `${CLASSES}\\${PROG_ID}`;
  if (on) {
    await reg('add', own, '/ve', '/d', '3D model', '/f');
    await reg('add', `${own}\\DefaultIcon`, '/ve', '/d', `${executable},0`, '/f');
    await reg('add', `${own}\\shell\\open\\command`, '/ve', '/d', `"${executable}" "%1"`, '/f');
  }
  for (const extension of EXTENSIONS) {
    const key = `${CLASSES}\\.${extension}`, current = await readDefault(key), before = await readDefault(own, `before.${extension}`);
    if (on) {
      if (current && current !== PROG_ID) await reg('add', own, '/v', `before.${extension}`, '/d', current, '/f');
      await reg('add', key, '/ve', '/d', PROG_ID, '/f');
      await reg('add', `${key}\\OpenWithProgids`, '/v', PROG_ID, '/d', '', '/f');
    } else if (current === PROG_ID) {
      await (before ? reg('add', key, '/ve', '/d', before, '/f') : reg('delete', key, '/ve', '/f'));
      await reg('delete', `${key}\\OpenWithProgids`, '/v', PROG_ID, '/f').catch(() => {});
    }
  }
  if (!on) await reg('delete', own, '/f').catch(() => {});
}
