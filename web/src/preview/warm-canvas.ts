let canvas: HTMLCanvasElement | undefined;

export function warmPreviewCanvas() {
  if (canvas) return;
  const next = document.createElement('canvas');
  const gl = next.getContext('webgl2', { alpha: true, depth: true, stencil: false, antialias: true, premultipliedAlpha: true,
    preserveDrawingBuffer: true, powerPreference: 'high-performance', failIfMajorPerformanceCaveat: false });
  if (!gl) return;
  gl.flush();
  canvas = next;
}

export function takePreviewCanvas(): HTMLCanvasElement | undefined {
  const taken = canvas;
  canvas = undefined;
  return taken;
}
