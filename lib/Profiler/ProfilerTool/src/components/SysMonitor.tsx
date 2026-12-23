import React, { useMemo } from 'react';
import type { SysMessage } from '../hooks/useProfilerSocket';

function polyline(pts: Array<[number, number]>): string {
  return pts.map(([x, y]) => `${x.toFixed(1)},${y.toFixed(1)}`).join(' ');
}

interface Props {
  samples: SysMessage[];
  average?: boolean;   // the cores show the average of the samples instead of the last one
}

const percent = (v: number) => `${(v * 100).toFixed(0)}%`;

// One bar per core, filled up to how busy it is.
const Cores: React.FC<{ values: number[]; when: string }> = ({ values, when }) => (
  <div style={{ display: 'flex', gap: 4, height: 56, margin: '6px 0 2px', paddingLeft: 40, maxWidth: 252 }}>
    {values.map((v, i) => (
      <div key={i} data-tip={`Core ${i}: ${percent(v)} busy ${when}`}
        style={{ flex: '1 1 0', maxWidth: 18, minWidth: 2, display: 'flex', flexDirection: 'column', gap: 2 }}>
        <div style={{ flex: 1, background: '#1e293b', borderRadius: 2, display: 'flex', alignItems: 'flex-end' }}>
          <div style={{ width: '100%', height: percent(Math.min(v, 1)), background: '#60a5fa', borderRadius: 2 }} />
        </div>
        {values.length <= 16 && (
          <span style={{ fontSize: 9, lineHeight: 1, color: '#64748b', textAlign: 'center' }}>{i}</span>
        )}
      </div>
    ))}
  </div>
);

export const SysMonitor: React.FC<Props> = ({ samples, average = false }) => {
  const cores = useMemo((): number[] => {
    if (!samples.length) return [];
    const last = samples[samples.length - 1].cpu;
    if (!average) return last;
    return last.map((_, i) => samples.reduce((sum, s) => sum + (s.cpu[i] ?? 0), 0) / samples.length);
  }, [samples, average]);

  const W = 300, H = 100, PL = 40, PB = 16, PT = 8, PR = 8;
  const CW = W - PL - PR, CH = H - PT - PB;

  const cpuPts = useMemo(() => {
    if (!samples.length) return [];
    const minTs = samples[0].ts, rangeTs = samples[samples.length - 1].ts - minTs || 1;
    return samples.map((s): [number, number] => {
      const busy = s.cpu.reduce((a, b) => a + b, 0) / Math.max(s.cpu.length, 1);
      return [PL + ((s.ts - minTs) / rangeTs) * CW, PT + CH - busy * CH];
    });
  }, [samples, CW, CH]);

  const ramChart = useMemo(() => {
    if (!samples.length) return null;
    const minTs   = samples[0].ts, maxTs = samples[samples.length - 1].ts;
    const rangeTs = maxTs - minTs || 1;
    const maxRam  = Math.max(...samples.map(s => s.ram_used + s.ram_free), 1);
    const toX     = (ts: number) => PL + ((ts - minTs) / rangeTs) * CW;
    const usedPts  = samples.map(s => [toX(s.ts), PT + CH - (s.ram_used / maxRam) * CH] as [number, number]);
    const totalPts = samples.map(s => [toX(s.ts), PT + CH - ((s.ram_used + s.ram_free) / maxRam) * CH] as [number, number]);
    const gb = (n: number) => (n / 1e9).toFixed(1) + 'G';
    return { usedPts, totalPts, maxRam, gb };
  }, [samples]);

  const netChart = useMemo(() => {
    if (!samples.length) return null;
    const allRx   = samples.map(s => Object.values(s.net).reduce((a, n) => a + n.rx_Bps, 0));
    const allTx   = samples.map(s => Object.values(s.net).reduce((a, n) => a + n.tx_Bps, 0));
    const maxNet  = Math.max(...allRx, ...allTx, 1);
    const toX     = (i: number) => PL + (i / Math.max(samples.length - 1, 1)) * CW;
    const toY     = (v: number) => PT + CH - (v / maxNet) * CH;
    const rxPts   = allRx.map((v, i): [number, number] => [toX(i), toY(v)]);
    const txPts   = allTx.map((v, i): [number, number] => [toX(i), toY(v)]);
    const fmtRate = (n: number) => n >= 1e6 ? (n / 1e6).toFixed(1) + 'MB/s' : (n / 1e3).toFixed(1) + 'KB/s';
    return { rxPts, txPts, fmtRate, maxNet };
  }, [samples]);

  if (!samples.length) return <div style={{ padding: 16, color: '#888' }}>No system data yet…</div>;

  return (
    <div style={{ color: '#ccc', fontFamily: 'monospace', fontSize: 12, display: 'flex', flexWrap: 'wrap', gap: 24, justifyContent: 'space-around' }}>
      {/* CPU */}
      <div style={{ marginBottom: 8 }}>
        <strong data-tip="How busy the computer is: the average of its cores over time, and each core under it">CPU</strong>
        <svg width={W} height={H} style={{ display: 'block' }}
          data-tip="Average of all the cores over time">
          <line x1={PL} y1={PT} x2={PL} y2={PT + CH} stroke="#555" strokeWidth={1}/>
          <line x1={PL} y1={PT + CH} x2={PL + CW} y2={PT + CH} stroke="#555" strokeWidth={1}/>
          <text x={PL - 2} y={PT + 8} textAnchor="end" fill="#888" fontSize={9}>100%</text>
          <text x={PL - 2} y={PT + CH} textAnchor="end" fill="#888" fontSize={9}>0%</text>
          <polyline points={polyline(cpuPts)} fill="none" stroke="#60a5fa" strokeWidth={1.5}/>
        </svg>
        <Cores values={cores} when={average ? 'on average in this part' : 'now'} />
      </div>

      {/* RAM */}
      <div style={{ marginBottom: 8 }}>
        <strong data-tip="Memory in use in the whole computer. The dashed line is all it has">RAM</strong>
        {ramChart && (
          <svg width={W} height={H} style={{ display: 'block' }}>
            <line x1={PL} y1={PT} x2={PL} y2={PT + CH} stroke="#555" strokeWidth={1}/>
            <line x1={PL} y1={PT + CH} x2={PL + CW} y2={PT + CH} stroke="#555" strokeWidth={1}/>
            <text x={PL - 2} y={PT + 10} textAnchor="end" fill="#888" fontSize={9}>{ramChart.gb(ramChart.maxRam)}</text>
            <polyline points={polyline(ramChart.totalPts)} fill="none" stroke="#555" strokeWidth={1} strokeDasharray="3 2"/>
            <polyline points={polyline(ramChart.usedPts)}  fill="none" stroke="#a78bfa" strokeWidth={2}/>
          </svg>
        )}
      </div>

      {/* Network */}
      <div>
        <strong data-tip="Bytes per second received (RX) and sent (TX) by the whole computer">Network</strong>
        {netChart && (
          <svg width={W} height={H} style={{ display: 'block' }}>
            <line x1={PL} y1={PT} x2={PL} y2={PT + CH} stroke="#555" strokeWidth={1}/>
            <line x1={PL} y1={PT + CH} x2={PL + CW} y2={PT + CH} stroke="#555" strokeWidth={1}/>
            <text x={PL - 2} y={PT + 10} textAnchor="end" fill="#888" fontSize={9}>{netChart.fmtRate(netChart.maxNet)}</text>
            <polyline points={polyline(netChart.rxPts)} fill="none" stroke="#34d399" strokeWidth={1.5}/>
            <polyline points={polyline(netChart.txPts)} fill="none" stroke="#fb923c" strokeWidth={1.5}/>
            <text x={PL + 8}  y={PT + 16} fill="#34d399" fontSize={9}>↓ RX</text>
            <text x={PL + 48} y={PT + 16} fill="#fb923c" fontSize={9}>↑ TX</text>
          </svg>
        )}
      </div>
    </div>
  );
};
