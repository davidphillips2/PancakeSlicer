import { toast } from './state/store';
import { appUrl } from './app-url';

export function watchForNewBuild(): void {
  const loaded = document.querySelector<HTMLMetaElement>('meta[name="orca-build"]')?.content;
  if (!loaded) return;
  let offered = false;
  const check = async () => {
    if (offered || document.visibilityState !== 'visible') return;
    try {
      const current = (await fetch(appUrl('/'), { method: 'HEAD', cache: 'no-store' })).headers.get('X-Build');
      if (!current || current === loaded || offered) return;
      offered = true;
      toast('update_ready', undefined, { action: { label: 'Reload', run: () => location.reload() } });
    } catch {}
  };
  window.addEventListener('vite:preloadError', check);
  setInterval(check, 5 * 60_000);
}
