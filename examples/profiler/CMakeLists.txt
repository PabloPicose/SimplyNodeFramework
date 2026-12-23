cmake_minimum_required(VERSION 3.26)

add_executable(snf_profiler_example profiler_example.cpp)

target_link_libraries(snf_profiler_example PRIVATE SNFProfiler)

# Start here: a commented tour of the macros and the dashboard.
add_executable(snf_profiler_tutorial tutorial.cpp)

target_link_libraries(snf_profiler_tutorial PRIVATE SNFNetwork SNFProfiler)
