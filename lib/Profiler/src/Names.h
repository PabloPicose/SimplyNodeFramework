#pragma once
#include <string>

namespace snf::profiler::detail {

/// Names the current thread unless it already has a name.
void setDefaultThreadName(const char* name);

/// {"type":"threads","names":{"<tid>":"<name>"}} with every named thread.
std::string serializeThreadNames();

/// True once after any thread was named or renamed.
bool takeThreadNamesChanged();

}  // namespace snf::profiler::detail
