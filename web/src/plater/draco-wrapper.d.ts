declare module 'three/examples/jsm/libs/draco/draco_wasm_wrapper.js' {
  const DracoDecoderModule: (opts?: { wasmBinary?: ArrayBuffer }) => Promise<unknown>;
  export default DracoDecoderModule;
}
