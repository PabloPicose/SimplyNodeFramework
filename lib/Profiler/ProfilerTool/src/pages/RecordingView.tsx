import React, { useMemo, useState } from 'react';
import type { MarkMessage } from '../hooks/useProfilerSocket';
import type { Recording } from '../recording';
import { samplesIn } from '../recording';
import { HELP } from '../help';
import { Help } from '../components/Tooltips';
import { filterMarks } from '../markUtils';
import type { CompleteSpan } from '../spanUtils';
import { ThreadNames } from '../threads';
import { CallStackPanel } from '../components/CallStackPanel';
import { EventsPanel } from '../components/EventsPanel';
import { MemoryGraph } from '../components/MemoryGraph';
import { Navigator } from '../components/Navigator';
import type { TimeWindow } from '../components/Navigator';
import { Section } from '../components/Section';
import { StatsPanel } from '../components/StatsPanel';
import { SysMonitor } from '../components/SysMonitor';
import { TraceTimeline } from '../components/TraceTimeline';

// What the timeline can draw without becoming slow.
const MAX_SPANS = 3000;
const MAX_POINTS = 600;
const MAX_SYS_POINTS = 120;
// System samples come every 500 ms: show at least this much around.
const MIN_SYS_NS = 30e9;

export const RecordingView: React.FC<{ recording: Recording }> = ({ recording }) => {
  // Starts at the end: what happened last is usually what matters.
  const [view, setView] = useState<TimeWindow>(() =>
    ({ from: Math.max(0, recording.endNs - 1e9), to: Math.max(recording.endNs, 1) }));
  const [filter, setFilter] = useState('');
  const [showLogs, setShowLogs] = useState(true);
  const [selectedMark, setSelectedMark] = useState<MarkMessage | null>(null);
  const [selectedSpan, setSelectedSpan] = useState<CompleteSpan | null>(null);

  const marks = useMemo(() => filterMarks(recording.marks, filter, showLogs), [recording, filter, showLogs]);
  const { spans, total } = useMemo(() => recording.spansIn(view.from, view.to, MAX_SPANS), [recording, view]);
  const marksInView = useMemo(() => marks.filter(m => m.ts >= view.from && m.ts <= view.to), [marks, view]);
  const mem = useMemo(() => samplesIn(recording.mem, view.from, view.to, MAX_POINTS, s => s.bytes), [recording, view]);
  const sys = useMemo(() => {
    const extra = Math.max(0, MIN_SYS_NS - (view.to - view.from)) / 2;
    return samplesIn(recording.sys, view.from - extra, view.to + extra, MAX_SYS_POINTS,
      s => s.cpu.reduce((a, b) => a + b, 0));
  }, [recording, view]);

  const selectMark = (m: MarkMessage | null) => {
    setSelectedMark(m);
    if (!m || (m.ts >= view.from && m.ts <= view.to)) return;
    // Bring it to the middle.
    const width = view.to - view.from;
    const from = Math.min(Math.max(m.ts - width / 2, 0), Math.max(recording.endNs - width, 0));
    setView({ from, to: from + width });
  };

  const notes = [
    `${recording.events.toLocaleString()} trace events`,
    recording.runs > 1 && `${recording.runs} runs of the application`,
    recording.dropped > 0 && `${recording.dropped.toLocaleString()} events dropped by the application`,
    recording.forgottenSpans > 0 && `the oldest ${recording.forgottenSpans.toLocaleString()} bars do not fit in memory: load fewer blocks to see them`,
    recording.forgottenMarks > 0 && `the oldest ${recording.forgottenMarks.toLocaleString()} marks and logs do not fit`,
  ].filter(Boolean).join(' · ');

  return (
    <ThreadNames.Provider value={recording.threadNames}>
      <div style={{ fontSize: 12, color: '#94a3b8', marginBottom: 12, textAlign: 'left' }}>{notes}</div>
      <div style={{ display: 'flex', gap: 16, alignItems: 'flex-start' }}>
        <div style={{ flex: 1, minWidth: 0 }}>
          <Section title="Recording" help={HELP.recording}>
            <Navigator recording={recording} marks={marks} window={view} onWindow={setView} />
          </Section>

          <Section title={total > spans.length
            ? `Trace Timeline (the ${spans.length.toLocaleString()} longest of ${total.toLocaleString()} bars: zoom in to see all)`
            : 'Trace Timeline'} help={HELP.timeline} scrollX>
            <TraceTimeline
              completeSpans={spans} selectedSpan={selectedSpan} onSelectSpan={setSelectedSpan}
              marks={marksInView} selectedMark={selectedMark} onSelectMark={selectMark} range={view}
            />
          </Section>

          <Section title="Events" help={HELP.events}>
            <EventsPanel
              marks={marks} total={recording.marks.length} filter={filter} onFilter={setFilter}
              showLogs={showLogs} onShowLogs={setShowLogs} selected={selectedMark} onSelect={selectMark}
            />
          </Section>

          <Section title="Statistics" help={HELP.statistics}>
            <StatsPanel stats={recording.stats} />
          </Section>

          <div style={{ display: 'flex', gap: 16, flexWrap: 'wrap' }}>
            <Section title="Memory" help={HELP.memory} flex="1 1 460px">
              <MemoryGraph samples={mem} marks={marksInView} selectedMark={selectedMark} onSelectMark={selectMark} />
            </Section>
            <Section title="System" help={HELP.system} flex="1 1 360px">
              <SysMonitor samples={sys} average />
            </Section>
          </div>
        </div>

        {selectedSpan && (
          <div style={{ position: 'sticky', top: 16 }}>
            <h2 style={{ fontSize: 13, color: '#94a3b8', margin: '0 0 6px' }}>Inspector<Help tip={HELP.inspector} /></h2>
            <CallStackPanel selected={selectedSpan} allSpans={spans} onClose={() => setSelectedSpan(null)} />
          </div>
        )}
      </div>
    </ThreadNames.Provider>
  );
};
