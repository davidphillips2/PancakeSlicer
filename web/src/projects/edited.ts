const ago = new Intl.RelativeTimeFormat(undefined, { numeric: 'auto', style: 'short' });
export function edited(t: number) {
  if(!t)return '—';
  const s = (t - Date.now()) / 1000;
  if (s > -60) return ago.format(0, 'minute');
  if (s > -3600) return ago.format(Math.round(s / 60), 'minute');
  if (s > -86400) return ago.format(Math.round(s / 3600), 'hour');
  if (s > -7 * 86400) return ago.format(Math.round(s / 86400), 'day');
  return new Date(t).toLocaleDateString();
}
