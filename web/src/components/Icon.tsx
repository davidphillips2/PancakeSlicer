import { appUrl } from '../app-url';
import { useSyncExternalStore } from 'react';
import { isDark, subscribeTheme } from '../theme';

const ICON_REV = 'ube-1';

export function Icon({ name, size = 16, className, title }: { name: string; size?: number; className?: string; title?: string }) {
  const dark = useSyncExternalStore(subscribeTheme, isDark);
  return <img src={appUrl(`/images/${dark ? 'dark/' : ''}${name}.svg?${ICON_REV}`)} width={size} height={size} className={className} alt={title ?? ''} draggable={false} />;
}

export function IconButton(props: {
  icon: string;
  title: string;
  onClick?: React.MouseEventHandler<HTMLButtonElement>;
  disabled?: boolean;
  active?: boolean;
  size?: number;
  className?: string;
  disabledReason?: string;
}) {
  return (
    <button
      type="button"
      className={`icon-btn ${props.active ? 'active' : ''} ${props.className ?? ''}`}
      aria-label={props.title}
      aria-description={props.disabled ? props.disabledReason : undefined}
      disabled={props.disabled}
      onClick={props.onClick}
    >
      <Icon name={props.icon} size={props.size ?? 16} />
    </button>
  );
}
