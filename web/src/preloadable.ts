import { createElement, lazy, memo, type ComponentProps, type ComponentType } from 'react';

const queue: Array<() => Promise<unknown>> = [];
let started = false, running = 0;
const LANES = 3;
const pages = new Map<string, () => Promise<unknown>>();
export const preloadPage = (page: string) => { void pages.get(page)?.().catch(() => {}); };
export const preloadOn = (page: string) => ({ onPointerEnter: () => preloadPage(page), onFocus: () => preloadPage(page) });

// eslint-disable-next-line @typescript-eslint/no-explicit-any -- the component type lazy() itself accepts
export function preloadable<T extends ComponentType<any>>(load: () => Promise<{ default: T }>, { idle = true, page = '' } = {}) {
  let loaded: T | null = null;
  let pending: Promise<{ default: T }> | null = null;
  const preload = () => pending ??= load().then((m) => { loaded = m.default; return m; }, (error: unknown) => { pending = null; throw error; });
  const Lazy = lazy(preload);
  const View = memo((props: ComponentProps<T>) => createElement((loaded ?? Lazy) as ComponentType<ComponentProps<T>>, props)) as unknown as (props: ComponentProps<T>) => ReturnType<typeof createElement>;
  if (idle) { queue.push(preload); drain(); }
  if (page) pages.set(page, preload);
  return Object.assign(View, { preload });
}

export function preloadViews() {
  started = true;
  drain();
}
function drain() {
  if (!started) return;
  while (running < LANES && queue.length) {
    const load = queue.shift()!;
    running++;
    whenIdle(() => void load().catch(() => {}).finally(() => { running--; drain(); }));
  }
}

export function whenIdle(task: () => void, timeout = 3000) {
  if ('requestIdleCallback' in window) requestIdleCallback(() => task(), { timeout });
  else setTimeout(task, 1500);
}

let lastInput = 0;
if (typeof window !== 'undefined') for (const type of ['pointermove', 'pointerdown', 'keydown', 'wheel'])
  window.addEventListener(type, () => { lastInput = performance.now(); }, { capture: true, passive: true });
export function whenQuiet(task: () => void, quiet = 1500): () => void {
  let timer = 0, done = false;
  const check = () => {
    const left = quiet - (performance.now() - lastInput);
    if (left > 0) timer = window.setTimeout(check, left);
    else whenIdle(() => { if (done) return; if (performance.now() - lastInput < quiet) check(); else task(); });
  };
  check();
  return () => { done = true; clearTimeout(timer); };
}
