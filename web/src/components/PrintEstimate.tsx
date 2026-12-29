import { useEstimate } from '../flow/auto-slice';
import { spacedTime } from '../preview/format';

export function PrintEstimate() {
  const estimate = useEstimate();
  if (!estimate) return null;
  const { timeS, grams } = estimate.summary;
  if (timeS == null && grams == null) return null;
  return (
    <div className="print-estimate" role="status" aria-label="Print estimate" aria-busy={!estimate.fresh}>
      {timeS != null && <span>{spacedTime(timeS)}</span>}
      {grams != null && <span>{grams.toFixed(1)} g</span>}
    </div>
  );
}
