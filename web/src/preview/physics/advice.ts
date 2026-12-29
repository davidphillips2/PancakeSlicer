import { MATERIALS, type SimEnv, type SimInput, type SimMods, type SimResult } from './sim';

export type Channel = 'temp' | 'thermal' | 'warp' | 'curl' | 'sag' | 'lean' | 'crack' | 'sheen' | 'flow' | 'string';

export interface Edit { type: 'process' | 'filament'; key: string; value: number | string }
export interface Fix { id: string; label: string; env?: Partial<SimEnv>; mods?: SimMods; edits?: Edit[] }
export interface Finding { id: string; channel: Channel; title: string; where: string; fixes: Fix[] }

export function metric(channel: Channel, r: SimResult): number {
  const s = r.stats;
  switch (channel) {
    case 'warp': return s.maxWarp > 0.02 ? s.maxWarp + 0.02 : Math.min(0.02, s.holdRatio * 0.01);
    case 'thermal': case 'temp': return s.hotShare;
    case 'sag': return s.maxSag;
    case 'sheen': return s.glossJump;
    case 'string': return s.stringCount + s.maxString;
    case 'curl': return s.maxCurl + 0.0001 * s.collisions;
    case 'lean': return s.tipZ >= 0 ? 10 + 1 / Math.max(0.01, s.tipMargin) : s.maxLean;
    case 'crack': return s.crackRisk;
    case 'flow': return s.starveShare + s.starve * 0.1 + s.bulge * 0.01;
  }
}

export function metricText(channel: Channel, r: SimResult): string {
  const s = r.stats;
  switch (channel) {
    case 'warp': return s.maxWarp > 0.02 ? `${s.maxWarp.toFixed(2)} mm` : `${Math.round(s.holdRatio * 100)}% of bed hold`;
    case 'thermal': case 'temp': return `${Math.round(s.hotShare * 100)}% too hot`;
    case 'sag': return `${s.maxSag.toFixed(2)} mm`;
    case 'sheen': return `${Math.round(s.glossJump * 100)}% step`;
    case 'string': return `${s.stringCount} travels`;
    case 'curl': return `${s.maxCurl.toFixed(2)} mm`;
    case 'lean': return s.tipZ >= 0 ? `tips at ${s.tipZ.toFixed(0)} mm` : `${s.maxLean.toFixed(2)} mm`;
    case 'crack': return `${Math.round(s.crackRisk * 100)}% of bond`;
    case 'flow': return s.starveShare > 0.005 ? `${Math.round(s.starveShare * 100)}% starved` : `${s.bulge.toFixed(2)} mm³ blobs`;
  }
}

const SIDES = ['left', 'front', 'right', 'back'];
export const draftSide = (deg: number) => SIDES[Math.round((((deg % 360) + 360) % 360) / 90) % 4];

function place(x: number, y: number, r: SimResult) {
  const [x0, y0, , x1, y1] = r.stats.bbox;
  const fx = (x - x0) / Math.max(1e-6, x1 - x0), fy = (y - y0) / Math.max(1e-6, y1 - y0);
  const h = fx < 0.33 ? 'left' : fx > 0.67 ? 'right' : '';
  const v = fy < 0.33 ? 'front' : fy > 0.67 ? 'back' : '';
  return h && v ? `${v} ${h} corner` : h || v ? `${h || v} side` : 'middle';
}

function outerSpeed(inp: SimInput): number {
  const v: [number, number][] = [];
  for (let i = 1; i < inp.n; ++i) {
    if ((inp.type[i] & 0x7f) !== 10 || (inp.role[i] !== 2 && inp.role[i] !== 3) || !(inp.feed[i] > 0)) continue;
    const l = Math.hypot(inp.pos[i * 3] - inp.pos[i * 3 - 3], inp.pos[i * 3 + 1] - inp.pos[i * 3 - 2]);
    if (l > 0) v.push([inp.feed[i], l]);
  }
  if (!v.length) return 0;
  v.sort((a, b) => a[0] - b[0]);
  const total = v.reduce((a, b) => a + b[1], 0);
  let acc = 0;
  for (const [f, l] of v) { acc += l; if (acc >= total * 0.2) return Math.max(10, Math.round(f / 5) * 5); }
  return v[v.length - 1][0];
}

export function analyze(inp: SimInput, env: SimEnv, r: SimResult, layerZ: (l: number) => number): Finding[] {
  const s = r.stats, mat = MATERIALS[env.material];
  const out: Finding[] = [];
  const z = (l: number) => `${layerZ(l).toFixed(1)} mm`;
  if (s.maxWarp > 0.05 || s.holdRatio > 0.8) {
    const fixes: Fix[] = [];
    if (env.draft > 0 && !env.shield) fixes.push({ id: 'shield', label: 'Draft shield', env: { shield: true }, edits: [{ type: 'process', key: 'draft_shield', value: 'enabled' }] });
    if (mat.tsol >= 80 && env.chamber < mat.tsol - 45) {
      const c = Math.min(65, mat.tsol - 40);
      fixes.push({ id: 'chamber', label: `Chamber ${c} °C`, env: { chamber: c }, edits: [{ type: 'filament', key: 'chamber_temperature', value: c }] });
    }
    if (env.brim < 5) fixes.push({ id: 'brim', label: 'Brim 5 mm', env: { brim: 5 }, edits: [{ type: 'process', key: 'brim_type', value: 'outer_only' }, { type: 'process', key: 'brim_width', value: 5 }] });
    if (Math.abs(env.bed - mat.bed) > 8) fixes.push({ id: 'bed', label: `Bed ${mat.bed} °C`, env: { bed: mat.bed } });
    const where = s.maxWarp > 0.05 ? `${place(s.warpX, s.warpY, r)}${s.warpOnsetZ >= 0 ? `, from ${s.warpOnsetZ.toFixed(1)} mm` : ''}` : `edge pull ${Math.round(s.holdRatio * 100)}% of bed hold`;
    const cause = env.draft > 0 ? `, draft from ${draftSide(env.draftFrom)}` : env.chamber < mat.tsol - 45 ? `, ${Math.round(mat.tsol - env.chamber)} °C below ${env.material} softening` : '';
    out.push({ id: 'warp', channel: 'warp', title: s.maxWarp > 0.05 ? 'Corner lift' : s.holdRatio > 1 ? 'Edge starting to peel' : 'Bed hold near limit', where: where + cause, fixes });
  }
  if (s.hotShare > 0.03 && r.hotLayers) {
    const [a, b] = r.hotLayers;
    out.push({
      id: 'heat', channel: 'thermal', title: 'Heat buildup', where: `${a === b ? `at ${z(a)}` : `${z(a)} to ${z(b)}`}, peak ${Math.round(s.peakSub)} °C`,
      fixes: [
        { id: 'layertime', label: 'Min layer time 12 s', mods: { minLayerTime: 12 }, edits: [{ type: 'filament', key: 'slow_down_layer_time', value: 12 }] },
        { id: 'heatfan', label: 'Fan 100% there', mods: { fanMin: 100, fanLayers: [a, b] }, edits: [{ type: 'filament', key: 'fan_max_speed', value: 100 }] },
      ],
    });
  }
  if (s.maxSag > 0.15) {
    const layers = r.sagLayers;
    out.push({
      id: 'sag', channel: 'sag', title: 'Droop', where: `${place(s.sagX, s.sagY, r)} at ${s.sagZ.toFixed(1)} mm`,
      fixes: [
        { id: 'sagfan', label: 'Fan 100% there', mods: { fanMin: 100, fanLayers: layers ?? undefined }, edits: [{ type: 'filament', key: 'overhang_fan_speed', value: 100 }] },
        { id: 'cooler', label: 'Nozzle −10 °C', mods: { nozzleDelta: -10 } },
      ],
    });
  }
  if (s.glossJump > 0.08) {
    const v = outerSpeed(inp), cap = Math.max(4, Math.round(env.maxFlow * 0.55));
    out.push({
      id: 'sheen', channel: 'sheen', title: 'Sheen band', where: `at ${s.glossJumpZ.toFixed(1)} mm`,
      fixes: [
        { id: 'flow', label: `Max flow ${cap} mm³/s`, mods: { flowCap: cap }, edits: [{ type: 'filament', key: 'filament_max_volumetric_speed', value: cap }] },
        ...(v > 0 ? [{ id: 'outer', label: `Outer wall ${v} mm/s`, mods: { outerSpeed: v }, edits: [{ type: 'process' as const, key: 'outer_wall_speed', value: v }] }] : []),
      ],
    });
  }
  if (s.stringCount > 5 || s.maxString > 0.6) {
    const len = Math.round((env.retract + 0.4) * 10) / 10;
    out.push({
      id: 'string', channel: 'string', title: 'Stringing', where: `${s.stringCount} travels over gaps`,
      fixes: [
        { id: 'retract', label: `Retraction ${len} mm`, mods: { retractAdd: 0.4 }, edits: [{ type: 'filament', key: 'filament_retraction_length', value: len }] },
        { id: 'ooze', label: 'Nozzle −10 °C', mods: { nozzleDelta: -10 } },
      ],
    });
  }
  if (s.maxCurl > 0.1 || s.collisions > 20) {
    out.push({
      id: 'curl', channel: 'curl', title: s.collisions > 20 ? 'Curl into nozzle' : 'Overhang curl',
      where: s.collideZ >= 0 ? `edges rise ${s.maxCurl.toFixed(2)} mm, nozzle hits from ${s.collideZ.toFixed(1)} mm` : `at ${s.curlZ.toFixed(1)} mm`,
      fixes: [
        { id: 'curlfan', label: 'Overhang fan 50%', mods: { fanScale: 0.5 }, edits: [{ type: 'filament', key: 'overhang_fan_speed', value: 50 }] },
        ...(env.chamber < mat.tsol - 20 ? [{ id: 'curlchamber', label: `Chamber ${Math.round(Math.min(65, mat.tsol - 15))} °C`, env: { chamber: Math.round(Math.min(65, mat.tsol - 15)) } }] : []),
        { id: 'curlslow', label: 'Speed −40%', mods: { speedScale: 0.6 } },
      ],
    });
  }
  if (s.crackRisk > 0.8) {
    const fixes: Fix[] = [];
    if (env.chamber < mat.tsol - 40) { const c = Math.min(65, mat.tsol - 40); fixes.push({ id: 'crackchamber', label: `Chamber ${c} °C`, env: { chamber: c }, edits: [{ type: 'filament', key: 'chamber_temperature', value: c }] }); }
    if (env.draft > 0 && !env.shield) fixes.push({ id: 'crackshield', label: 'Draft shield', env: { shield: true }, edits: [{ type: 'process', key: 'draft_shield', value: 'enabled' }] });
    fixes.push({ id: 'crackhot', label: 'Nozzle +10 °C', mods: { nozzleDelta: 10 } });
    fixes.push({ id: 'crackfan', label: 'Fan 50%', mods: { fanScale: 0.5 }, edits: [{ type: 'filament', key: 'fan_max_speed', value: 50 }] });
    out.push({ id: 'crack', channel: 'crack', title: 'Layer split risk', where: `at ${s.crackZ.toFixed(1)} mm, weakest weld ${Math.round(s.minWeld * 100)}%`, fixes });
  }
  if (s.tipZ >= 0 || s.maxLean > 0.15) {
    out.push({
      id: 'lean', channel: 'lean', title: s.tipZ >= 0 ? 'Knock-over' : 'Tower wobble',
      where: s.tipZ >= 0 ? `breaks loose at ${s.tipZ.toFixed(1)} mm` : `sways ${s.maxLean.toFixed(2)} mm at ${s.leanZ.toFixed(0)} mm`,
      fixes: [
        { id: 'leanbrim', label: 'Brim 8 mm', env: { brim: 8 }, edits: [{ type: 'process', key: 'brim_type', value: 'outer_only' }, { type: 'process', key: 'brim_width', value: 8 }] },
        { id: 'leanslow', label: 'Speed −50%', mods: { speedScale: 0.5 } },
        ...(env.surface === 'glass' || env.surface === 'cool' ? [{ id: 'leanpei', label: 'Textured PEI', env: { surface: 'textured' as const } }] : []),
      ],
    });
  }
  if (s.maxFoot > 0.15) {
    out.push({
      id: 'foot', channel: 'sag', title: "Elephant's foot", where: `bottom layers bulge ${s.maxFoot.toFixed(2)} mm`,
      fixes: [{ id: 'footbed', label: `Bed ${Math.max(20, env.bed - 10)} °C`, env: { bed: Math.max(20, env.bed - 10) } }],
    });
  }
  if (s.starveShare > 0.02 || s.bulge > 0.3) {
    const cap = Math.max(4, Math.round(env.maxFlow * 0.8));
    out.push({
      id: 'flow', channel: 'flow', title: s.starveShare > 0.02 ? 'Under-extrusion' : 'Corner blobs',
      where: s.starveShare > 0.02 ? `${Math.round(s.starveShare * 100)}% of path, up to ${Math.round(s.starve * 100)}% short` : `pressure lag at corners, ${s.bulge.toFixed(2)} mm³`,
      fixes: [
        { id: 'flowcap', label: `Max flow ${cap} mm³/s`, mods: { flowCap: cap }, edits: [{ type: 'filament', key: 'filament_max_volumetric_speed', value: cap }] },
        { id: 'flowhot', label: 'Nozzle +10 °C', mods: { nozzleDelta: 10 } },
      ],
    });
  }
  const rank: Record<string, number> = { lean: 0, crack: 1, warp: 2, curl: 3, flow: 4, sag: 5, foot: 6, heat: 7, sheen: 8, string: 9 };
  return out.sort((a, b) => (rank[a.id] ?? 9) - (rank[b.id] ?? 9));
}
