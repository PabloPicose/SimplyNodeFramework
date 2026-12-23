import React, { useEffect, useState } from 'react';

const WIDTH = 300;

// Shows the text of the attribute data-tip of whatever is under the mouse, or has
// the focus. One of these serves the whole page.
export const Tooltips: React.FC = () => {
  const [tip, setTip] = useState<{ text: string; box: DOMRect } | null>(null);

  useEffect(() => {
    const show = (e: Event) => {
      const element = e.target instanceof Element ? e.target.closest('[data-tip]') : null;
      const text = element?.getAttribute('data-tip');
      setTip(element && text ? { text, box: element.getBoundingClientRect() } : null);
    };
    const hide = () => setTip(null);
    document.addEventListener('mouseover', show);
    document.addEventListener('focusin', show);
    document.addEventListener('focusout', hide);
    document.addEventListener('scroll', hide, true);
    return () => {
      document.removeEventListener('mouseover', show);
      document.removeEventListener('focusin', show);
      document.removeEventListener('focusout', hide);
      document.removeEventListener('scroll', hide, true);
    };
  }, []);

  if (!tip) return null;
  const { box, text } = tip;
  const above = box.bottom > window.innerHeight - 140;
  return (
    <div role="tooltip" style={{
      position: 'fixed', zIndex: 2000, maxWidth: WIDTH, pointerEvents: 'none',
      left: Math.max(8, Math.min(box.left, window.innerWidth - WIDTH - 24)),
      ...(above ? { bottom: window.innerHeight - box.top + 6 } : { top: box.bottom + 6 }),
      background: '#1e293b', color: '#e2e8f0', border: '1px solid #475569', borderRadius: 6,
      padding: '8px 10px', fontFamily: 'monospace', fontSize: 12, lineHeight: 1.45, textAlign: 'left',
      whiteSpace: 'pre-line', boxShadow: '0 4px 16px rgba(0,0,0,0.5)',
    }}>{text}</div>
  );
};

// The "?" next to a title.
export const Help: React.FC<{ tip: string }> = ({ tip }) => (
  <span data-tip={tip} tabIndex={0} aria-label={tip} style={{
    display: 'inline-block', width: 14, height: 14, lineHeight: '14px', borderRadius: '50%', marginLeft: 6,
    background: '#334155', color: '#cbd5e1', fontSize: 10, textAlign: 'center', cursor: 'help',
  }}>?</span>
);
