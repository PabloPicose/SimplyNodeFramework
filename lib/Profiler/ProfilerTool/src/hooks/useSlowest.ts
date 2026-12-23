import { useState } from 'react';
import type { CompleteSpan } from '../spanUtils';

export interface SpanName {
  cat: string;
  name: string;
}

export interface Slowest {
  of: SpanName | null;       // null: anything of the application
  calls: CompleteSpan[];     // the longest first
  index: number;
  start: (of: SpanName | null) => void;
  go: (index: number) => void;
}

// Walks through the longest calls of a name. They are looked for when starting.
export function useSlowest(
  find: (of: SpanName | null) => CompleteSpan[], show: (s: CompleteSpan) => void,
): Slowest {
  const [state, setState] = useState<{ of: SpanName | null; calls: CompleteSpan[]; index: number }>(
    { of: null, calls: [], index: 0 });
  return {
    ...state,
    start: of => {
      const calls = find(of);
      setState({ of, calls, index: 0 });
      if (calls.length) show(calls[0]);
    },
    go: index => {
      setState(s => ({ ...s, index }));
      show(state.calls[index]);
    },
  };
}
