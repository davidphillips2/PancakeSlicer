import { sha256 } from './sha256';

const post = (message: { id: number; digest?: string }) => (self as unknown as Worker).postMessage(message);
(self as unknown as Worker).onmessage = ({ data: { id, blob } }: MessageEvent<{ id: number; blob: Blob }>) => {
  sha256(blob).then((digest) => post({ id, digest }), () => post({ id }));
};
