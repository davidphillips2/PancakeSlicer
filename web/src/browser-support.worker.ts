self.postMessage({ module: import.meta.url, error: typeof DecompressionStream === 'undefined' || typeof ReadableStream === 'undefined' ||
  typeof TransformStream === 'undefined' || typeof fetch === 'undefined' ||
  typeof Blob.prototype.stream !== 'function' ? 'Required streaming features are unavailable in workers.' : '' });
try {
  const gl = new OffscreenCanvas(1, 1).getContext('webgl2', { antialias: true });
  gl?.getExtension('EXT_color_buffer_float');
  gl?.getParameter(gl.MAX_TEXTURE_SIZE);
} catch {
}
self.postMessage({ graphics: true });
