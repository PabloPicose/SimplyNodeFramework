// An application that uses the profiler without any #ifdef of its own.
// Built with profiling on and off (see CMakeLists.txt).

#include <cstdint>
#include <cstdio>
#include <string>

#include "Profiler/Macros.h"
#include "SNFCore/Application.h"

int g_evaluated = 0;

// Counts how often a macro evaluates its arguments.
const char* spanName()
{
    ++g_evaluated;
    return "work";
}

void work(bool traced)
{
    TRACE_EVENT("app");
    TRACE_EVENT("app", spanName());
    SNF_PROFILER_THREAD_NAME("worker");
    SNF_PROFILER_THREAD_INFO("does the work");

    // Each macro must be a single statement in both modes.
    if (traced)
        TRACE_EVENT_BEGIN("app", spanName());
    else
        std::puts("not traced");
    TRACE_EVENT_END("app");

    TRACE_MEMORY_ALLOC(nullptr, 16);
    TRACE_MEMORY_FREE(nullptr);
    TRACE_MARK("app", std::string("mark ") + spanName());
    const int onlyForTheCounter = 3;
    TRACE_COUNTER("spans", onlyForTheCounter);
    TRACE_COUNTER(spanName(), 1);
}

int main(int argc, char** argv)
{
    const std::uint16_t port = 0;  // any free port
    SNF_PROFILER_SET_PORT(port);
    SNF_PROFILER_RECORD("");  // no file
    snf::Application app(argc, argv);
    work(true);

#ifdef SNF_ENABLE_PROFILING
    const int expected = 4;
#else
    const int expected = 0;  // no cost at all: not even the arguments
#endif
    if (g_evaluated != expected) {
        std::fprintf(stderr, "macro arguments evaluated %d times, expected %d\n", g_evaluated, expected);
        return 1;
    }
    return 0;
}
