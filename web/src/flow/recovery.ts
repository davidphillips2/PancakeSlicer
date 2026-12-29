export function recoverySignature(signature: string): string {
  let a = 2166136261, b = 5381;
  for (let i = 0; i < signature.length; i++) { a = Math.imul(a ^ signature.charCodeAt(i), 16777619); b = Math.imul(b, 33) ^ signature.charCodeAt(i); }
  return `${(a >>> 0).toString(16)}-${(b >>> 0).toString(16)}`;
}
