import * as THREE from 'three';
import type { PlateObject } from '../state/store';
import { engineFrame, partBox } from './geometry';
import type { StressView } from './stressOverlay';

export interface HeatGrid { cell: number; min: [number, number, number]; size: [number, number, number] }
export type HeatViews = Partial<Record<StressView, Uint8Array>>;
export interface Heat { views: Partial<Record<StressView, THREE.Data3DTexture>>; frame: THREE.Matrix4; placed: THREE.Matrix4; strength?: number; noWalls?: string; materials: Map<string, THREE.MeshStandardMaterial> }

const RED = [0.13572138, 4.6153926, -42.66032258, 132.13108234, -152.94239396, 59.28637943];
const GREEN = [0.09140261, 2.19418839, 4.84296658, -14.18503333, 4.27729857, 2.82956604];
const BLUE = [0.1066733, 12.64194608, -60.58204836, 110.36276771, -89.90310912, 27.34824973];
export function heatColour(t: number): [number, number, number] {
  const x = 0.1 + 0.85 * Math.min(1, Math.max(0, t));
  return [RED, GREEN, BLUE].map((k) => Math.round(255 * Math.min(1, Math.max(0, k.reduceRight((sum, c) => sum * x + c, 0))))) as [number, number, number];
}
export const heatScale = `linear-gradient(to right, ${Array.from({ length: 13 }, (_, i) => `rgb(${heatColour(i / 12).join(' ')})`).join(', ')})`;

let ramp: THREE.DataTexture | null = null;
function rampTexture(): THREE.DataTexture {
  if (ramp) return ramp;
  ramp = new THREE.DataTexture(new Uint8Array(Array.from({ length: 128 }, (_, i) => [...heatColour(i / 127), 255]).flat()), 128, 1);
  ramp.colorSpace = THREE.SRGBColorSpace;
  ramp.minFilter = ramp.magFilter = THREE.LinearFilter;
  ramp.needsUpdate = true;
  return ramp;
}

export const wallColour = (pairs: number) => `rgb(${heatColour(0.16 + 0.24 * pairs).join(' ')})`;

function grown(level: Uint8Array, [nx, ny, nz]: [number, number, number]): Uint8Array<ArrayBuffer> {
  let from = Uint8Array.from(level);
  for (let pass = 0; pass < 4; pass++) {
    const to = Uint8Array.from(from);
    for (let z = 0; z < nz; z++) for (let y = 0; y < ny; y++) for (let x = 0; x < nx; x++) {
      const i = x + nx * (y + ny * z);
      if (from[i]) continue;
      let sum = 0, count = 0;
      const add = (inside: boolean, k: number) => { if (inside && from[k]) { sum += from[k]; count++; } };
      add(x > 0, i - 1); add(x + 1 < nx, i + 1); add(y > 0, i - nx); add(y + 1 < ny, i + nx); add(z > 0, i - nx * ny); add(z + 1 < nz, i + nx * ny);
      if (count) to[i] = Math.round(sum / count);
    }
    from = to;
  }
  return from;
}

const LEVEL_COLOUR = 'diffuseColor.rgb = texture2D(heatRamp, vec2(clamp((texture(heatLevels, vHeat).r * 255.0 - 1.0) / 254.0, 0.004, 0.996), 0.5)).rgb;';
const WALL_COLOUR = `float heatPairs = abs(vHeatRise) > 0.97 ? 0.0 : floor(texture(heatLevels, vHeat).r * 255.0 - 0.5);
diffuseColor.rgb = heatPairs < 0.5 ? vec3(0.55) : texture2D(heatRamp, vec2(0.16 + 0.24 * heatPairs, 0.5)).rgb;`;

export function heatView(heat: Heat | undefined, wanted: StressView | null): StressView {
  return wanted && heat?.views[wanted] ? wanted : wanted === null && heat?.views.infill ? 'infill' : wanted === null && heat?.views.walls ? 'walls' : 'stress';
}

export function buildHeat(o: PlateObject, grid: HeatGrid, views: HeatViews, strength?: number, noWalls?: string): Heat {
  const texture = (level: Uint8Array) => {
    const levels = new THREE.Data3DTexture(grown(level, grid.size), ...grid.size);
    levels.format = THREE.RedFormat;
    levels.minFilter = levels.magFilter = THREE.LinearFilter;
    levels.unpackAlignment = 1;
    levels.needsUpdate = true;
    return levels;
  };
  const placed = engineFrame(o), corner = partBox(o, placed).min.add(new THREE.Vector3(...grid.min));
  const frame = new THREE.Matrix4().makeScale(...grid.size.map((n) => 1 / (n * grid.cell)) as [number, number, number])
    .multiply(new THREE.Matrix4().makeTranslation(-corner.x, -corner.y, -corner.z)).multiply(placed);
  return { views: Object.fromEntries(Object.entries(views).map(([k, level]) => [k, texture(level)])), frame, placed, strength, noWalls, materials: new Map() };
}

export function heatMaterial(heat: Heat, view: StressView, matrix?: number[]): THREE.MeshStandardMaterial {
  const key = `${view}|${matrix?.join() ?? ''}`, walls = view === 'walls';
  let m = heat.materials.get(key);
  if (m) return m;
  m = new THREE.MeshStandardMaterial({ roughness: 0.8, metalness: 0, polygonOffset: true, polygonOffsetFactor: 1, polygonOffsetUnits: 1 });
  const own = matrix && new THREE.Matrix4().fromArray(matrix), frame = own ? heat.frame.clone().multiply(own) : heat.frame;
  const [, , x, , , , y, , , , z] = (own ? heat.placed.clone().multiply(own) : heat.placed).elements, up = new THREE.Vector3(x, y, z).normalize();
  m.onBeforeCompile = (shader) => {
    Object.assign(shader.uniforms, { heatLevels: { value: heat.views[view] ?? heat.views.stress }, heatRamp: { value: rampTexture() }, heatFrame: { value: frame }, heatUp: { value: up } });
    shader.vertexShader = shader.vertexShader.replace('#include <common>', '#include <common>\nuniform mat4 heatFrame;\nuniform vec3 heatUp;\nvarying vec3 vHeat;\nvarying float vHeatRise;')
      .replace('#include <begin_vertex>', '#include <begin_vertex>\nvHeat = (heatFrame * vec4(position, 1.0)).xyz;\nvHeatRise = dot(normalize(normal), heatUp);');
    shader.fragmentShader = shader.fragmentShader.replace('#include <common>', '#include <common>\nuniform highp sampler3D heatLevels;\nuniform sampler2D heatRamp;\nvarying vec3 vHeat;\nvarying float vHeatRise;')
      .replace('#include <color_fragment>', `#include <color_fragment>\n${walls ? WALL_COLOUR : LEVEL_COLOUR}`);
  };
  m.customProgramCacheKey = () => (walls ? 'stress-walls' : 'stress-heat');
  heat.materials.set(key, m);
  return m;
}

export function dropHeat(heat: Heat) {
  for (const levels of Object.values(heat.views)) levels.dispose();
  for (const m of heat.materials.values()) m.dispose();
  heat.materials.clear();
}
