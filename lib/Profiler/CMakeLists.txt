cmake_minimum_required(VERSION 3.26)

set(INCLUDE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/include")
set(SRC_DIR "${CMAKE_CURRENT_SOURCE_DIR}/src")

# ── Profiling disabled ────────────────────────────────────────────────────────
# Same target and header as the real library, but nothing is compiled, linked or
# defined: without SNF_ENABLE_PROFILING every macro in Macros.h is empty.
if(NOT SNF_PROFILER_ACTIVE)
    add_library(SNFProfiler INTERFACE)

    target_sources(SNFProfiler
        INTERFACE
            FILE_SET HEADERS
            BASE_DIRS "${INCLUDE_DIR}"
            FILES "${INCLUDE_DIR}/Profiler/Macros.h"
    )

    target_link_libraries(SNFProfiler INTERFACE SNFCore)
    target_compile_features(SNFProfiler INTERFACE cxx_std_17)

    add_library(SNFProfiler::SNFProfiler ALIAS SNFProfiler)

    install(TARGETS SNFProfiler
        EXPORT SNFProfilerTargets
        FILE_SET HEADERS DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
    )

    install(
        EXPORT SNFProfilerTargets
        FILE SNFProfilerTargets.cmake
        DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/SNFProfiler
    )

    if(SNF_ENABLE_TESTS)
        add_subdirectory(test)
    endif()

    return()
endif()

# ── Profiling enabled ─────────────────────────────────────────────────────────
# The web dashboard (ProfilerTool, built with `npm run build`) is compiled into
# the library, so ProfilerServer can serve it without any file on disk.
set(DASHBOARD_DIR "${CMAKE_CURRENT_SOURCE_DIR}/dashboard")
set(DASHBOARD_CPP "${CMAKE_CURRENT_BINARY_DIR}/DashboardAssets.cpp")
file(GLOB_RECURSE DASHBOARD_FILES CONFIGURE_DEPENDS "${DASHBOARD_DIR}/*")
add_custom_command(
    OUTPUT "${DASHBOARD_CPP}"
    COMMAND "${CMAKE_COMMAND}" "-DINPUT_DIR=${DASHBOARD_DIR}" "-DOUTPUT=${DASHBOARD_CPP}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/EmbedDashboard.cmake"
    DEPENDS ${DASHBOARD_FILES} "${CMAKE_CURRENT_SOURCE_DIR}/cmake/EmbedDashboard.cmake"
    COMMENT "Embedding the profiler dashboard"
    VERBATIM
)

add_library(SNFProfiler STATIC)

target_sources(SNFProfiler
    PRIVATE
        "${SRC_DIR}/TraceBuffer.cpp"
        "${SRC_DIR}/MemoryTracker.cpp"
        "${SRC_DIR}/ProfilerNode.cpp"
        "${SRC_DIR}/ProfilerServer.cpp"
        "${SRC_DIR}/SysMonitor.cpp"
        "${SRC_DIR}/Serialization.cpp"
        "${SRC_DIR}/Counters.cpp"
        "${SRC_DIR}/Marks.cpp"
        "${SRC_DIR}/Names.cpp"
        "${SRC_DIR}/TraceRecorder.cpp"
        "${DASHBOARD_CPP}"
    PUBLIC
        FILE_SET HEADERS
        BASE_DIRS "${INCLUDE_DIR}"
        FILES
            "${INCLUDE_DIR}/Profiler/TraceEvent.h"
            "${INCLUDE_DIR}/Profiler/TraceBuffer.h"
            "${INCLUDE_DIR}/Profiler/MemoryTracker.h"
            "${INCLUDE_DIR}/Profiler/ProfilerNode.h"
            "${INCLUDE_DIR}/Profiler/ProfilerServer.h"
            "${INCLUDE_DIR}/Profiler/SysMonitor.h"
            "${INCLUDE_DIR}/Profiler/Macros.h"
            "${INCLUDE_DIR}/Profiler/Serialization.h"
            "${INCLUDE_DIR}/Profiler/integration.h"
)

target_link_libraries(SNFProfiler
    PUBLIC
        SNFCore
        SNFWebSocket
        SNFHttpServer
)

target_include_directories(SNFProfiler
    PUBLIC
        $<BUILD_INTERFACE:${INCLUDE_DIR}>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
    PRIVATE
        "${SRC_DIR}"
)

target_compile_features(SNFProfiler PUBLIC cxx_std_17)

target_compile_definitions(SNFProfiler PUBLIC SNF_ENABLE_PROFILING)

# Recordings are compressed when zlib is available. To build without it anyway:
# -DCMAKE_DISABLE_FIND_PACKAGE_ZLIB=ON
find_package(ZLIB QUIET)
if(ZLIB_FOUND)
    target_link_libraries(SNFProfiler PRIVATE ZLIB::ZLIB)
    target_compile_definitions(SNFProfiler PRIVATE SNF_PROFILER_HAS_ZLIB)
    message(STATUS "SNFProfiler: recordings compressed with zlib ${ZLIB_VERSION_STRING}")
else()
    message(STATUS "SNFProfiler: zlib not found, recordings are not compressed")
endif()
set(SNF_PROFILER_HAS_ZLIB "${ZLIB_FOUND}" PARENT_SCOPE)

# SNFProfiler provides strong definitions of init/shutdown/disableMemoryTracker
# that override the weak no-ops compiled into SNFCore (Application.cpp).
# With a STATIC library the linker only pulls in object files that resolve
# undefined references; because Application.cpp already defines those symbols
# (weakly) the SNFProfiler object files would be skipped unless we force them.
# --whole-archive guarantees every object file in the library is included so
# the strong symbols win.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" OR CMAKE_SYSTEM_NAME STREQUAL "Darwin")
    target_link_options(SNFProfiler INTERFACE
        "LINKER:--whole-archive"
        $<TARGET_FILE:SNFProfiler>
        "LINKER:--no-whole-archive"
    )
endif()

add_library(SNFProfiler::SNFProfiler ALIAS SNFProfiler)

install(TARGETS SNFProfiler
    EXPORT SNFProfilerTargets
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    FILE_SET HEADERS DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
)

# The same page, to open recordings without any application running.
install(FILES "${DASHBOARD_DIR}/index.html"
    DESTINATION ${CMAKE_INSTALL_DATADIR}/SNFProfiler
    RENAME snf-profiler.html
)

install(
    EXPORT SNFProfilerTargets
    FILE SNFProfilerTargets.cmake
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/SNFProfiler
)

if(SNF_ENABLE_TESTS)
    add_subdirectory(test)
endif()
