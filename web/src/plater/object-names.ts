export const plainName = (name: string) => name.replace(/\.(stl|obj|3mf|drc|step|stp|amf|ply)$/i, '');
export function objectLabels(objects: readonly { id: number; name: string }[]): Map<number, string> {
  const seen = new Map<string, number>(), out = new Map<number, string>();
  for (const o of objects) {
    const base = plainName(o.name), n = (seen.get(base) ?? 0) + 1;
    seen.set(base, n);
    out.set(o.id, n > 1 ? `${base} (${n})` : base);
  }
  return out;
}
export function copiesIn(name: string): number {
  const text = name.replace(/\.[^.]+$/, '').replace(/\s*\(\d+\)$/, '').replace(/[\s_-]\d+mm$/i, '');
  const m = /^(.*)[\s_\-.]x(\d\d?)$/i.exec(text) ?? /^(.*)[([](?:x\s?(\d\d?)|(\d\d?)\s?x)[)\]]$/i.exec(text) ?? /^()(\d\d?)x[\s_-]/i.exec(text);
  const n = Number(m?.[2] ?? m?.[3] ?? 1);
  return m && !/(^|[\s_-])m\d+$/i.test(m[1]) && n >= 1 && n <= 30 ? n : 1;
}
