import { createContext, useCallback, useContext } from 'react';

// Names given by the application, by thread id.
export const ThreadNames = createContext<Record<string, string>>({});

export function useThreadLabel(): (tid: number) => string {
  const names = useContext(ThreadNames);
  return useCallback(tid => names[tid] ?? `T${tid.toString(16).slice(-4).toUpperCase()}`, [names]);
}
