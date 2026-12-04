const root = new URL(import.meta.env.DEV ? '/' : '../', import.meta.url);
export const appRoot = root.pathname;
export const appUrl = (path: string) => new URL(/^\/(?!\/)/.test(path) ? path.slice(1) : path, root).href;
