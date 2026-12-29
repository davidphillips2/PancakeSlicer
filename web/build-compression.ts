import { createHash } from 'node:crypto';
import { copyFileSync, existsSync, mkdirSync, readdirSync, readFileSync, renameSync, rmSync, statSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { promisify } from 'node:util';
import { brotliCompress, constants, gzip } from 'node:zlib';
import type { Plugin } from 'vite';

const brotliAsync = promisify(brotliCompress);
const gzipAsync = promisify(gzip);
const encode: Record<string, (data: Buffer) => Promise<Buffer>> = {
  gz: (data) => gzipAsync(data, { level: 9 }),
  br: (data) => brotliAsync(data, { params: { [constants.BROTLI_PARAM_QUALITY]: 11, [constants.BROTLI_PARAM_SIZE_HINT]: data.length } }),
};

const TEXT = /\.(js|mjs|css|json|svg|txt|map|wasm)$/;
const walk = (dir: string): string[] => readdirSync(dir).flatMap((name) => {
  const path = join(dir, name);
  return statSync(path).isDirectory() ? walk(path) : [path];
});

export function buildCompression(): Plugin {
  let outDir = '';
  let cache = '';
  return {
    name: 'orca-build-compression',
    apply: 'build',
    configResolved(config) {
      outDir = config.build.outDir.startsWith('/') ? config.build.outDir : join(config.root, config.build.outDir);
      cache = join(config.root, 'node_modules/.cache/build-compression', `${process.versions.zlib}-${process.versions.brotli}`);
    },
    async closeBundle() {
      mkdirSync(cache, { recursive: true });
      const used = new Set<string>();
      await Promise.all(walk(outDir).filter((file) => TEXT.test(file) && !file.endsWith('index.html')).flatMap((file) => {
        const data = readFileSync(file);
        if (data.length < 1024) return [];
        const hash = createHash('sha256').update(data).digest('hex');
        return Object.keys(encode).map(async (type) => {
          const name = `${hash}.${type}`;
          const stored = join(cache, name);
          used.add(name);
          if (!existsSync(stored)) {
            const part = `${stored}.${process.pid}.tmp`;
            writeFileSync(part, await encode[type](data));
            renameSync(part, stored);
          }
          copyFileSync(stored, `${file}.${type}`);
        });
      }));
      for (const name of readdirSync(cache)) if (!used.has(name) && !name.endsWith('.tmp')) rmSync(join(cache, name));
    },
  };
}
