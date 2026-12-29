import { appUrl } from '../app-url';
import * as THREE from 'three';
import { STLLoader } from 'three/examples/jsm/loaders/STLLoader.js';
import type { PrinterPreset } from '../state/store';
import { bedAsset } from './bed-assets';
import { bedBounds, parsePoints } from './geometry';
import { nozzleAreas, nozzleStrips } from './nozzleReach';
import { isCanvasDark, isDark } from '../theme';

const token = (name: string, fallback: number) => { const v = parseInt(getComputedStyle(document.documentElement).getPropertyValue(name).trim().slice(1), 16); return Number.isNaN(v) ? fallback : v; };
export const sceneColors = () => {
  const outline = token('--bed-outline', 0x9e9e9e);
  return { background: token('--canvas', 0xd3d3d3), plate: token('--bed-plate', 0x363636), texture: token('--bed-texture', 0x323232), grid: token('--bed-grid', 0x646464), outline, model: token('--bed-texture', 0x2c2c2c), shell: outline };
};

function bedAssetUrl(machine: PrinterPreset | undefined, kind: 'model' | 'texture') {
  const custom = machine?.config[`bed_custom_${kind}`];
  const bundled = machine?.[`bed_${kind}`];
  return custom ? bedAsset(String(custom)) : bundled ? appUrl(`/profiles/${machine?.vendor ?? ''}/${bundled}`) : '';
}

export const bedKey = (machine: PrinterPreset | undefined) =>
  JSON.stringify([machine?.name, machine?.config.printable_area, machine?.config.printable_height, machine?.config.extruder_printable_area, bedAssetUrl(machine, 'texture'), bedAssetUrl(machine, 'model'), isDark(), isCanvasDark()]);

export function showBedFor(bed: THREE.Object3D | null | undefined, camera: THREE.Camera, gridlines = true) {
  if (!bed) return;
  const below = camera.getWorldDirection(new THREE.Vector3()).z >= 0;
  for (const c of bed.children) {
    if (c.userData.solid) c.visible = !below && c.userData.on !== false;
    if (c.userData.grid) c.visible = gridlines;
  }
}

type BedResource = THREE.BufferGeometry | THREE.Texture;
type BedCache<T> = Map<string, { value: Promise<T | null>; refs: number }>;
const stlCache: BedCache<THREE.BufferGeometry> = new Map();
const texCache: BedCache<THREE.Texture> = new Map();

function acquire<T extends BedResource>(cache: BedCache<T>, url: string, load: () => Promise<T>, releases: (() => void)[]) {
  let entry = cache.get(url);
  if (!entry) {
    entry = { value: load().catch(() => null), refs: 0 };
    cache.set(url, entry);
  }
  const owned = entry;
  owned.refs++;
  releases.push(() => {
    if (--owned.refs) return;
    cache.delete(url);
    void owned.value.then((resource) => resource?.dispose());
  });
  return owned.value;
}

async function loadStl(url: string) {
  const response = await fetch(url);
  if (!response.ok) throw new Error('Bed model unavailable');
  const g = new STLLoader().parse(await response.arrayBuffer());
  g.computeVertexNormals();
  return g;
}

async function loadSvgTexture(url: string) {
  const img = await new THREE.ImageLoader().loadAsync(url);
  const k = 2048 / Math.max(img.width, img.height);
  const c = document.createElement('canvas');
  c.width = Math.max(1, Math.round(img.width * k));
  c.height = Math.max(1, Math.round(img.height * k));
  c.getContext('2d')!.drawImage(img, 0, 0, c.width, c.height);
  const t = new THREE.CanvasTexture(c);
  t.colorSpace = THREE.SRGBColorSpace;
  t.anisotropy = 8;
  return t;
}

export type Bed = THREE.Group & { dispose(): void };

export function buildBed(machine: PrinterPreset | undefined, onReady: () => void): Bed {
  let disposed = false;
  const releases: (() => void)[] = [];
  let modelGeometry: THREE.BufferGeometry | undefined;
  const group = Object.assign(new THREE.Group(), {
    dispose() {
      if (disposed) return;
      disposed = true;
      group.removeFromParent();
      for (const child of group.children as (THREE.Mesh | THREE.LineSegments)[]) {
        if (child.geometry !== modelGeometry) child.geometry.dispose();
        (child.material as THREE.Material).dispose();
      }
      group.clear();
      for (const release of releases) release();
    },
  });
  group.name = 'bed';
  const colors = sceneColors();
  const area = parsePoints(machine?.config.printable_area);
  const valid = area.length >= 3 && area.every(({ x, y }) => Math.abs(x) <= 100_000 && Math.abs(y) <= 100_000);
  const pts = valid ? area : [new THREE.Vector2(0, 0), new THREE.Vector2(200, 0), new THREE.Vector2(200, 200), new THREE.Vector2(0, 200)];
  const { min, max } = bedBounds(pts);
  const shape = new THREE.Shape(pts);

  const plateGeo = new THREE.ExtrudeGeometry(shape, { depth: 1, bevelEnabled: false });
  plateGeo.translate(0, 0, -1.02);
  const plate = new THREE.Mesh(plateGeo, new THREE.MeshLambertMaterial({ color: colors.plate }));
  plate.receiveShadow = false;
  plate.userData.solid = true;
  group.add(plate);

  const texMat = new THREE.MeshBasicMaterial({ color: colors.texture, transparent: true, depthWrite: false });
  const surfGeo = new THREE.ShapeGeometry(shape);
  const sp = surfGeo.attributes.position, uv = surfGeo.attributes.uv;
  for (let i = 0; i < sp.count; i++) uv.setXY(i, (sp.getX(i) - min.x) / (max.x - min.x || 1), (sp.getY(i) - min.y) / (max.y - min.y || 1));
  const surf = new THREE.Mesh<THREE.BufferGeometry, THREE.MeshBasicMaterial>(surfGeo, texMat);
  surf.position.z = 0.01;
  surf.userData.solid = true;
  group.add(surf);

  const grid: number[] = [];
  for (let x = Math.ceil(min.x / 10) * 10; x <= max.x; x += 10) grid.push(x, min.y, 0.02, x, max.y, 0.02);
  for (let y = Math.ceil(min.y / 10) * 10; y <= max.y; y += 10) grid.push(min.x, y, 0.02, max.x, y, 0.02);
  const gridGeo = new THREE.BufferGeometry();
  gridGeo.setAttribute('position', new THREE.Float32BufferAttribute(grid, 3));
  const gridLines = new THREE.LineSegments(gridGeo, new THREE.LineBasicMaterial({ color: colors.grid, transparent: true, opacity: 0.45 }));
  gridLines.userData.grid = true;
  group.add(gridLines);

  const outline = new THREE.LineLoop(
    new THREE.BufferGeometry().setFromPoints(pts.map((p) => new THREE.Vector3(p.x, p.y, 0.03))),
    new THREE.LineBasicMaterial({ color: colors.outline }),
  );
  group.add(outline);

  const strips = nozzleStrips(pts, nozzleAreas(machine?.config));
  if (strips.length) {
    const fill: number[] = [], hatch: number[] = [], step = 10;
    for (const { x0, y0, x1, y1 } of strips) {
      fill.push(x0, y0, 0.015, x1, y0, 0.015, x1, y1, 0.015, x0, y0, 0.015, x1, y1, 0.015, x0, y1, 0.015);
      hatch.push(x0, y0, 0.025, x1, y0, 0.025, x1, y0, 0.025, x1, y1, 0.025, x1, y1, 0.025, x0, y1, 0.025, x0, y1, 0.025, x0, y0, 0.025);
      for (let c = Math.ceil((y0 - x1) / step) * step; c < y1 - x0; c += step) {
        const a = Math.max(x0, y0 - c), b = Math.min(x1, y1 - c);
        if (b > a) hatch.push(a, a + c, 0.025, b, b + c, 0.025);
      }
    }
    const fillGeo = new THREE.BufferGeometry();
    fillGeo.setAttribute('position', new THREE.Float32BufferAttribute(fill, 3));
    const band = new THREE.Mesh(fillGeo, new THREE.MeshBasicMaterial({ color: colors.outline, transparent: true, opacity: 0.1, depthWrite: false }));
    band.userData.solid = true;
    group.add(band);
    const hatchGeo = new THREE.BufferGeometry();
    hatchGeo.setAttribute('position', new THREE.Float32BufferAttribute(hatch, 3));
    group.add(new THREE.LineSegments(hatchGeo, new THREE.LineBasicMaterial({ color: colors.outline, transparent: true, opacity: 0.4 })));
  }

  const modelUrl = bedAssetUrl(machine, 'model'), textureUrl = bedAssetUrl(machine, 'texture');
  if (modelUrl) {
    void acquire(stlCache, modelUrl, () => loadStl(modelUrl), releases).then((g) => {
      if (!g || disposed) return;
      modelGeometry = g;
      g.computeBoundingBox();
      const bb = g.boundingBox!;
      const model = new THREE.Mesh(g, new THREE.MeshLambertMaterial({ color: colors.model }));
      const bbl = !machine?.config.bed_custom_model && !!machine?.bed_model?.startsWith('bbl-3dp-');
      const c = bedBounds(pts).center;
      model.position.set(bbl ? 0 : c.x, bbl ? 0 : c.y, -bb.max.z - 0.03);
      model.userData.solid = true;
      group.add(model);
      plate.visible = plate.userData.on = false;
      if (bbl) {
        const w = bb.max.x - bb.min.x, h = bb.max.y - bb.min.y;
        const tg = new THREE.PlaneGeometry(w, h);
        tg.translate(bb.min.x + w / 2, bb.min.y + h / 2, 0.005);
        surf.geometry.dispose();
        surf.geometry = tg;
      }
      onReady();
    });
  }
  if (textureUrl) {
    void acquire(texCache, textureUrl, () => loadSvgTexture(textureUrl), releases).then((t) => {
      if (!t || disposed) return;
      texMat.map = t;
      texMat.color.set(0xffffff);
      texMat.needsUpdate = true;
      onReady();
    });
  }
  return group;
}
