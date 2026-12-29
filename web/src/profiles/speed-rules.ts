import rules from '../../../server/profile_rules.json';
export interface SpeedModel { schema: 2; multipliers: Record<string, number>; outerWallCeiling: number }
export interface SpeedDetail { base: number; multiplier: number; requested: number; speed: number;  limit: string; override?: string;  unset?: number; flowCap?: number; printerMax?: number; width: number; height: number; acceleration: number }
export const SPEED_FEATURES = rules.speedFeatures;
export const SPEED_KEYS = new Set(SPEED_FEATURES.map(f => f.key));
const seeds: Record<string, { multipliers: Record<string, number>; outerWallCeiling: number }> = rules.speedIntents;
export function newSpeedModel(seed = 'standard'): SpeedModel {
  const preset = seeds[seed];
  if (!preset) throw new Error('Unrecognized speed template: ' + seed);
  return { schema: 2, multipliers: Object.fromEntries(SPEED_FEATURES.map(f => [f.key, preset.multipliers[f.key] ?? 1])), outerWallCeiling: preset.outerWallCeiling };
}
export function speedModelOf(profile: unknown): SpeedModel | undefined {
  return (profile as { auto?: { speedModel?: SpeedModel } } | undefined)?.auto?.speedModel;
}
