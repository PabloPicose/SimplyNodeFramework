import React, { useMemo, useState } from 'react';
import type { MarkMessage } from '../hooks/useProfilerSocket';
import type { Recording } from '../recording';
import { samplesIn } from '../recording';
import { HELP } from '../help';
import { Help } from '../components/Tooltips';
import type { MarkGroup } from '../markUtils';
import { filterMarks } from '../markUtils';
import type { CompleteSpan } from '../spanUtils';
import { ThreadNames } from '../threads';
import { CallStackPanel } from '../components/CallStackPanel';
import { EventsPanel } from '../components/EventsPanel';
import { MemoryGraph } from '../components/MemoryGraph';
import { Navigator } from '../components/Navigator';
import { AutomaticToggle, TimeControls } from '../components/TimeControls';
import { useTimeCursor } from '../hooks/useTimeCursor';
import { useFixedTime } from '../hooks/useTimeControl';
import { SlowestCalls } from '../components/SlowestCalls';
import { useSlowest } from '../hooks/useSlowest';
import { around, centered } from '../timeView';
import { Section } from '../components/Section';
import { StatsPanel } from '../components/StatsPanel';
import { CountersGraph } from '../components/CountersGraph';
import { AppMonitor } from '../components/AppMonitor';
import { SysMonitor } from '../components/SysMonitor';
import { TraceTimeline } from '../components/TraceTimeline';

// What the timeline can draw without becoming slow.
const MAX_SPANS = 3000;
const MAX_SYS_POINTS = 120;
// System samples come every 500 ms: show at least this much around.
const MIN_SYS_NS = 30e9;

export const RecordingView: React.FC<{ recording: Recording }> = ({ recording }) => {
  // Starts at the end: what happened last is usually what matters.
  const time = useFixedTime(1e9, recording.endNs,
    ts => new Date(recording.startWall + ts / 1e6).toLocaleTimeString());
  const { view } = time;
  const [filter, setFilter] = useState('');
  const [group, setGroup] = useState<MarkGroup>({});
  const [selectedMark, setSelectedMark] = useState<MarkMessage | null>(null);
  const [automatic, setAutomatic] = useState(true);
  const [selectedSpan, setSelectedSpan] = useState<CompleteSpan | null>(null);

  const marks = useMemo(() => filterMarks(recording.marks, filter, group), [recording, filter, group]);
  const { spans, total } = useMemo(() => recording.spansIn(view.from, view.to, MAX_SPANS, automatic), [recording, view, automatic]);
  const sys = useMemo(() => {
    const extra = Math.max(0, MIN_SYS_NS - (view.to - view.from)) / 2;
    return samplesIn(recording.sys, view.from - extra, view.to + extra, MAX_SYS_POINTS,
      s => s.cpu.reduce((a, b) => a + b, 0));
  }, [recording, view]);

  const goTo = (ts: number) => time.setView(centered(ts, view.to - view.from));
  const goToMark = (m: MarkMessage | null) => {
    setSelectedMark(m);
    if (m) goTo(m.ts);
  };

  const cursor = useTimeCursor({ timeline: view, memory: view }, () => {});
  const slowest = useSlowest(of => recording.slowest(of), s => {
    setSelectedSpan(s);
    time.setView(around(s));
  });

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
            <Navigator recording={recording} marks={marks} window={view} onWindow={time.setView} />
          </Section>

          <Section title={total > spans.length
            ? `Trace Timeline (the ${spans.length.toLocaleString()} longest of ${total.toLocaleString()} bars: zoom in to see all)`
            : 'Trace Timeline'} help={HELP.timeline}>
            <SlowestCalls slowest={slowest} names={recording.stats} />
            <TimeControls time={time} widths={[1e7, 1e8, 1e9, 1e10]} cursor={cursor}>
              <AutomaticToggle on={automatic} onChange={setAutomatic} />
            </TimeControls>
            <TraceTimeline
              automatic={automatic} spans={spans} about={recording.threadAbout} sys={recording.sys} time={time} cursor={cursor} selectedSpan={selectedSpan} onSelectSpan={setSelectedSpan}
              marks={marks} selectedMark={selectedMark} onSelectMark={setSelectedMark}
            />
          </Section>

          <Section title="Memory" help={HELP.memory}>
            <MemoryGraph
              samples={recording.mem} time={time} cursor={cursor} running={selectedSpan ? { from: selectedSpan.beginNs, to: selectedSpan.endNs } : undefined}
              marks={marks} selectedMark={selectedMark}
              onSelectMark={goToMark} onGoTo={goTo}
            />
          </Section>

          {Object.keys(recording.counters).length > 0 && (
            <Section title="Counters" help={HELP.counters}>
              <CountersGraph counters={recording.counters} time={time} cursor={cursor} />
            </Section>
          )}

          <Section title="Events" help={HELP.events}>
            <EventsPanel
              marks={marks} all={recording.marks} filter={filter} onFilter={setFilter}
              group={group} onGroup={setGroup} selected={selectedMark} onSelect={goToMark}
            />
          </Section>

          <Section title="Statistics" help={HELP.statistics}>
            <StatsPanel stats={recording.stats} onPick={slowest.start} />
          </Section>

          <Section title="Application" help={HELP.application}>
            <AppMonitor samples={sys} average />
          </Section>

          <Section title="System" help={HELP.system}>
            <SysMonitor samples={sys} average />
          </Section>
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
