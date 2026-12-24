# The same application source must build and run with and without profiling.
add_executable(SNFProfilerConsumerApp ConsumerApp.cpp)
target_link_libraries(SNFProfilerConsumerApp PRIVATE SNFProfiler)
add_test(NAME SNFProfilerConsumerApp COMMAND SNFProfilerConsumerApp)

if(NOT SNF_PROFILER_ACTIVE)
    return()
endif()

# What the app gets when SNFProfiler is built without profiling, so that a build
# with profiling covers the no-op macros too.
add_executable(SNFProfilerConsumerAppDisabled ConsumerApp.cpp)
target_link_libraries(SNFProfilerConsumerAppDisabled PRIVATE SNFCore)
target_include_directories(SNFProfilerConsumerAppDisabled PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../include")
add_test(NAME SNFProfilerConsumerAppDisabled COMMAND SNFProfilerConsumerAppDisabled)

add_executable(SNFProfilerTests
    asan_options.cpp
    TraceBufferTests.cpp
    MemoryTrackerTests.cpp
    CountersTests.cpp
    MacrosTests.cpp
    ProfilerNodeTests.cpp
    ProfilerServerTests.cpp
    SysMonitorTests.cpp
    EventLoopProfilingTests.cpp
    SerializationTests.cpp
    RecordingTests.cpp
    "${CMAKE_CURRENT_SOURCE_DIR}/../../../test/support/SyscallFailure.cpp"
)

target_link_libraries(SNFProfilerTests
    PRIVATE
        SNFProfiler
        SNFJson
        GTest::gtest_main
)
target_include_directories(SNFProfilerTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../../../test/support"
                                                    "${CMAKE_CURRENT_SOURCE_DIR}/../src")
if(SNF_ENABLE_SQLITE)
    target_sources(SNFProfilerTests PRIVATE DatabaseProfilingTests.cpp)
    target_link_libraries(SNFProfilerTests PRIVATE SNFDatabase)
endif()
if(ZLIB_FOUND)
    target_link_libraries(SNFProfilerTests PRIVATE ZLIB::ZLIB)
    target_compile_definitions(SNFProfilerTests PRIVATE SNF_PROFILER_HAS_ZLIB)
endif()

include(GoogleTest)
gtest_discover_tests(SNFProfilerTests
    TEST_PREFIX "SNFProfilerTests."
)
