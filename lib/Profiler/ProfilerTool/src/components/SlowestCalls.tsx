import React from 'react';
import type { Slowest, SpanName } from '../hooks/useSlowest';
import type { SpanStat } from '../spanStats';
import { shortTime } from '../timeView';
import { Button } from './Section';

const keyOf = (n: SpanName) => `${n.cat}\0${n.name}`;

export const SlowestCalls: React.FC<{ slowest: Slowest; names: SpanStat[] }> = ({ slowest, names }) => {
  const { of, calls, index } = slowest;
  const sorted = [...names].sort((a, b) => a.name.localeCompare(b.name));
  return (
    <div style={{ display: 'flex', gap: 6, marginBottom: 8, fontSize: 12, color: '#94a3b8', alignItems: 'center', flexWrap: 'wrap' }}>
      <Button data-tip="Go to the call that took the longest, to see what happened around it" onClick={() => slowest.start(of)}>
        Go to the slowest
      </Button>
      <select
        aria-label="Slowest of" value={of ? keyOf(of) : ''}
        onChange={e => slowest.start(sorted.find(n => keyOf(n) === e.target.value) ?? null)}
        style={{ background: '#1e293b', color: '#e2e8f0', border: '1px solid #334155', borderRadius: 4, font: 'inherit', padding: '2px 6px', maxWidth: 260 }}
      >
        <option value="">of all my code</option>
        {sorted.map(n => <option key={keyOf(n)} value={keyOf(n)}>{n.name} ({n.cat})</option>)}
      </select>
      {calls.length > 0 && (
        <>
          <Button data-tip="A slower one" aria-label="Slower" disabled={index === 0} onClick={() => slowest.go(index - 1)}>◀</Button>
          <span style={{ color: '#e2e8f0' }}>
            {index + 1} of {calls.length}: {calls[index].name}, {shortTime(calls[index].endNs - calls[index].beginNs)}
          </span>
          <Button data-tip="The next slowest" aria-label="Next slowest" disabled={index + 1 >= calls.length} onClick={() => slowest.go(index + 1)}>▶</Button>
        </>
      )}
    </div>
  );
};
