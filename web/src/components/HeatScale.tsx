import { heatScale, wallColour } from '../plater/stressHeat';
import type { StressView } from '../plater/stressOverlay';
import type { StressPlan } from '../stress-preview';

export function HeatScale({ view, plan }: { view: StressView; plan: StressPlan }) {
  if (view === 'walls') return <span className="wall-scale">{[1, 2, 3].filter((k) => 2 * k <= plan.walls).map((k) => <span key={k}><i style={{ background: wallColour(k) }} />+{2 * k}</span>)}</span>;
  const [low, high] = view === 'infill' ? [`${plan.low}%`, `${plan.high}%`] : ['Low', 'High'];
  return <><span>{low}</span><span className="heat-bar" style={{ backgroundImage: heatScale }} /><span>{high}</span></>;
}
