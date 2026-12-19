import dracoWasmUrl from 'three/examples/jsm/libs/draco/draco_decoder.wasm?url';

interface DracoStatus { ok(): boolean; error_msg(): string }
interface DracoFloat32Array { size(): number; GetValue(i: number): number }
interface DracoInt32Array { GetValue(i: number): number }
interface DracoMesh { num_faces(): number }
interface DracoDecoder {
  GetEncodedGeometryType(buf: unknown): number;
  DecodeBufferToMesh(buf: unknown, mesh: DracoMesh): DracoStatus;
  GetAttributeId(mesh: DracoMesh, type: number): number;
  GetAttribute(mesh: DracoMesh, id: number): unknown;
  GetAttributeFloatForAllPoints(mesh: DracoMesh, attr: unknown, out: DracoFloat32Array): boolean;
  GetFaceFromMesh(mesh: DracoMesh, index: number, out: DracoInt32Array): boolean;
}
interface DracoModule {
  TRIANGULAR_MESH: number;
  POSITION: number;
  DecoderBuffer: new () => { Init(data: Int8Array, length: number): void };
  Decoder: new () => DracoDecoder;
  Mesh: new () => DracoMesh;
  DracoFloat32Array: new () => DracoFloat32Array;
  DracoInt32Array: new () => DracoInt32Array;
  destroy(obj: unknown): void;
}

let modulePromise: Promise<DracoModule> | undefined;

function loadDraco(): Promise<DracoModule> {
  return modulePromise ??= (async () => {
    const [{ default: DracoDecoderModule }, res] = await Promise.all([
      import('three/examples/jsm/libs/draco/draco_wasm_wrapper.js'),
      fetch(dracoWasmUrl),
    ]);
    if (!res.ok) throw new Error(`Failed to load Draco decoder (${res.status})`);
    return (await DracoDecoderModule({ wasmBinary: await res.arrayBuffer() })) as DracoModule;
  })().catch((e) => {
    modulePromise = undefined;
    throw e;
  });
}

export async function parseDrc(buf: ArrayBuffer): Promise<Float32Array> {
  const draco = await loadDraco();
  const buffer = new draco.DecoderBuffer();
  const decoder = new draco.Decoder();
  const mesh = new draco.Mesh();
  const positions = new draco.DracoFloat32Array();
  const face = new draco.DracoInt32Array();
  try {
    buffer.Init(new Int8Array(buf), buf.byteLength);
    if (decoder.GetEncodedGeometryType(buffer) !== draco.TRIANGULAR_MESH) {
      throw new Error('it does not contain a triangular Draco mesh.');
    }
    const status = decoder.DecodeBufferToMesh(buffer, mesh);
    if (!status.ok()) throw new Error(status.error_msg() || 'Draco decode failed.');
    const attrId = decoder.GetAttributeId(mesh, draco.POSITION);
    if (attrId < 0) throw new Error('the Draco mesh has no vertex positions.');
    const attr = decoder.GetAttribute(mesh, attrId);
    if (!decoder.GetAttributeFloatForAllPoints(mesh, attr, positions)) {
      throw new Error('failed to read Draco vertex positions.');
    }
    const faces = mesh.num_faces();
    if (!faces) throw new Error('there are no triangles in it.');
    const pts = new Float32Array(positions.size());
    for (let i = 0; i < pts.length; i++) pts[i] = positions.GetValue(i);
    const out = new Float32Array(faces * 9);
    for (let f = 0, o = 0; f < faces; f++) {
      decoder.GetFaceFromMesh(mesh, f, face);
      for (let v = 0; v < 3; v++) {
        const p = face.GetValue(v) * 3;
        out[o++] = pts[p];
        out[o++] = pts[p + 1];
        out[o++] = pts[p + 2];
      }
    }
    return out;
  } finally {
    draco.destroy(face);
    draco.destroy(positions);
    draco.destroy(mesh);
    draco.destroy(decoder);
    draco.destroy(buffer);
  }
}
