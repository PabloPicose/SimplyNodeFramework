cmake_minimum_required(VERSION 3.26)

add_executable(snf_profiler_example profiler_example.cpp)

target_link_libraries(snf_profiler_example PRIVATE SNFProfiler)

# Start here: a commented tour of the macros and the dashboard.
add_executable(snf_profiler_tutorial tutorial.cpp)

target_link_libraries(snf_profiler_tutorial PRIVATE SNFNetwork SNFProfiler)

# Then this one: tasks, pooled nodes and databases, side by side.
if(SNF_ENABLE_SQLITE)
    add_executable(snf_profiler_tutorial_hilos tutorial_hilos.cpp)

    target_link_libraries(snf_profiler_tutorial_hilos PRIVATE SNFDatabase SNFProfiler)
    if(SNF_ENABLE_MYSQL)
        target_compile_definitions(snf_profiler_tutorial_hilos PRIVATE TUTORIAL_MYSQL)
    endif()
endif()
