import { bakeStl } from './meshcore';

const IDENTITY = [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1];

export function split(soup: Float32Array): Blob[] {
  const nVerts = soup.length / 3;
  const nTris = nVerts / 3;
  if (nTris < 3) return [];

  const bits = new Uint32Array(soup.buffer, soup.byteOffset, soup.length);
  let vSize = 1;
  while (vSize < nVerts * 1.5) vSize <<= 1;
  const vMask = vSize - 1;
  const vTable = new Int32Array(vSize).fill(-1);
  const vKeys = new Uint32Array(nVerts * 3);
  const index = new Uint32Array(nVerts);
  let unique = 0;

  for (let i = 0; i < nVerts; i++) {
    const o = i * 3;
    const bx = soup[o] === 0 ? 0 : bits[o];
    const by = soup[o + 1] === 0 ? 0 : bits[o + 1];
    const bz = soup[o + 2] === 0 ? 0 : bits[o + 2];
    let h = Math.imul(bx ^ (bx >>> 15), 73856093) ^ Math.imul(by ^ (by >>> 15), 19349663) ^ Math.imul(bz ^ (bz >>> 15), 83492791);
    h = Math.imul(h ^ (h >>> 13), 0x9e3779b1);
    h = (h ^ (h >>> 16)) & vMask;
    for (;;) {
      const j = vTable[h];
      if (j < 0) {
        vTable[h] = unique;
        const ko = unique * 3;
        vKeys[ko] = bx;
        vKeys[ko + 1] = by;
        vKeys[ko + 2] = bz;
        index[i] = unique++;
        break;
      }
      const ko = j * 3;
      if (vKeys[ko] === bx && vKeys[ko + 1] === by && vKeys[ko + 2] === bz) {
        index[i] = j;
        break;
      }
      h = (h + 1) & vMask;
    }
  }

  const parent = Int32Array.from({ length: nTris }, (_, t) => t);
  const root = (t: number) => {
    while (parent[t] !== t) t = parent[t] = parent[parent[t]];
    return t;
  };

  let eSize = 1;
  while (eSize < nVerts * 1.5) eSize <<= 1;
  const eMask = eSize - 1;
  const heads = new Int32Array(eSize).fill(-1), next = new Int32Array(nVerts).fill(-1), paired = new Uint8Array(nVerts);
  const after = (e: number) => e - e % 3 + (e + 1) % 3;
  const slot = (u: number, v: number) => {
    let h = Math.imul(u, 0x9e3779b1) ^ Math.imul(v, 0x85ebca6b);
    h = (h ^ (h >>> 16)) & eMask;
    while (heads[h] >= 0 && (index[heads[h]] !== u || index[after(heads[h])] !== v)) h = (h + 1) & eMask;
    return h;
  };
  for (let e = nVerts - 1; e >= 0; e--) {
    const h = slot(index[e], index[after(e)]);
    next[e] = heads[h];
    heads[h] = e;
  }
  for (let e = 0; e < nVerts; e++) {
    if (paired[e]) continue;
    const t = (e / 3) | 0;
    let other = heads[slot(index[after(e)], index[e])];
    while (other >= 0 && (paired[other] || other < 3 * t + 3)) other = next[other];
    if (other < 0) continue;
    paired[e] = paired[other] = 1;
    parent[root((other / 3) | 0)] = root(t);
  }
  for (let e = 0; e < nVerts; e++) {
    const twin = next[e];
    if (twin < 0 || next[twin] >= 0 || paired[e] || paired[twin] || heads[slot(index[e], index[after(e)])] !== e || heads[slot(index[after(e)], index[e])] >= 0) continue;
    parent[root((twin / 3) | 0)] = root((e / 3) | 0);
  }

  const size = new Int32Array(nTris);
  for (let t = 0; t < nTris; t++) size[root(t)]++;
  const around = (e: number) => [heads[slot(index[after(e)], index[e])], heads[slot(index[e], index[after(e)])]];
  for (let t = 0; t < nTris; t++) {
    const mine = root(t), tip = index[3 * t + 2];
    if (size[mine] >= 3) continue;
    let copy = false;
    for (let other of around(3 * t)) for (; other >= 0; other = next[other]) copy ||= ((other / 3) | 0) !== t && index[after(after(other))] === tip;
    if (copy) continue;
    for (let k = 0; k < 3; k++)
      for (let other of around(3 * t + k))
        for (; other >= 0 && parent[mine] === mine; other = next[other]) {
          const near = root((other / 3) | 0);
          if (size[near] >= 3) parent[mine] = near;
        }
  }

  const compId = new Int32Array(nTris).fill(-1);
  const compCounts: number[] = [];
  for (let t = 0; t < nTris; t++) {
    const r = root(t);
    let cid = compId[r];
    if (cid < 0) {
      cid = compCounts.length;
      compId[r] = cid;
      compCounts.push(0);
    }
    compCounts[cid]++;
  }

  const nComps = compCounts.length;
  const parts: (Float32Array | null)[] = new Array(nComps);
  const offsets = new Int32Array(nComps);
  for (let c = 0; c < nComps; c++) {
    parts[c] = compCounts[c] >= 3 ? new Float32Array(compCounts[c] * 9) : null;
  }

  for (let t = 0; t < nTris; t++) {
    const r = root(t);
    const cid = compId[r];
    const part = parts[cid];
    if (!part) continue;
    const dst = offsets[cid];
    offsets[cid] = dst + 9;
    const src = t * 9;
    for (let k = 0; k < 9; k++) part[dst + k] = soup[src + k];
  }

  const pieces: Blob[] = [];
  for (let c = 0; c < nComps; c++) {
    const part = parts[c];
    if (!part) continue;
    let volume = 0;
    const ox = part[0], oy = part[1], oz = part[2];
    for (let t = 0; t < part.length; t += 9) {
      const ax = part[t] - ox, ay = part[t + 1] - oy, az = part[t + 2] - oz;
      const bx = part[t + 3] - ox, by = part[t + 4] - oy, bz = part[t + 5] - oz;
      const cx = part[t + 6] - ox, cy = part[t + 7] - oy, cz = part[t + 8] - oz;
      volume += ax * (by * cz - bz * cy) + ay * (bz * cx - bx * cz) + az * (bx * cy - by * cx);
    }
    if (volume < 0) {
      for (let t = 0; t < part.length; t += 9) {
        const tx = part[t + 3], ty = part[t + 4], tz = part[t + 5];
        part[t + 3] = part[t + 6];
        part[t + 4] = part[t + 7];
        part[t + 5] = part[t + 8];
        part[t + 6] = tx;
        part[t + 7] = ty;
        part[t + 8] = tz;
      }
    }
    pieces.push(bakeStl(part, null, IDENTITY));
  }
  return pieces;
}
