#include "SNFCore/NodePtr.h"

#include "SNFCore/ProfilerHooks.h"

namespace snf::detail {

std::uint64_t slotQueued() { return profiler::detail::workQueued(); }

SlotScope::SlotScope(std::uint64_t queuedAt) { profiler::detail::onWorkBegin("snf", "slot", queuedAt); }

SlotScope::~SlotScope() { profiler::detail::onWorkEnd(); }

}  // namespace snf::detail
