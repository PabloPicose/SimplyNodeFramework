import React from 'react';
import { Help } from './Tooltips';

export const Section: React.FC<React.PropsWithChildren<{ title: string; help: string; flex?: string; scrollX?: boolean }>> = ({
  title, help, flex, scrollX, children,
}) => (
  <section style={{ marginBottom: 20, flex, minWidth: 0 }}>
    <h2 style={{ fontSize: 13, color: '#94a3b8', margin: '0 0 6px' }}>{title}<Help tip={help} /></h2>
    <div style={{ background: '#0f172a', borderRadius: 6, padding: 8, overflowX: scrollX ? 'auto' : undefined }}>
      {children}
    </div>
  </section>
);

export const Button: React.FC<React.ButtonHTMLAttributes<HTMLButtonElement> & { active?: boolean }> = ({
  active, style, ...rest
}) => (
  <button
    {...rest}
    style={{
      padding: '2px 12px', borderRadius: 12, fontSize: 12, fontFamily: 'inherit',
      cursor: rest.disabled ? 'default' : 'pointer', opacity: rest.disabled ? 0.4 : 1,
      background: active ? '#78350f' : '#1e293b',
      color:      active ? '#fbbf24' : '#e2e8f0',
      border: `1px solid ${active ? '#fbbf24' : '#334155'}`,
      ...style,
    }}
  />
);
