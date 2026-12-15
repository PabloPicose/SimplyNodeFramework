cmake_minimum_required(VERSION 3.26)

include(FetchContent)

# Reusable Emscripten shell template path for consumers built from source.
set(SNFWIDGETS_EMSCRIPTEN_SHELL_FILE
    "${CMAKE_CURRENT_SOURCE_DIR}/shell.html"
    CACHE INTERNAL "Path to SNFWidgets Emscripten shell.html template"
)

# ── Headless mode ─────────────────────────────────────────────────────────────
#
# SNF_WIDGETS_HEADLESS builds the widgets, layouts and ImGui core with no
# platform layer: no GLFW, no OpenGL and no ApplicationNode. Tests drive the
# widgets through an ImGui context they create themselves, so they need no
# window, display or GPU.
if(NOT DEFINED SNF_WIDGETS_HEADLESS)
    option(SNF_WIDGETS_HEADLESS "Build SNFWidgets without GLFW, OpenGL and ApplicationNode" OFF)
endif()
if(SNF_WIDGETS_HEADLESS AND EMSCRIPTEN)
    message(FATAL_ERROR "SNF_WIDGETS_HEADLESS cannot be combined with Emscripten: the web build needs a window.")
endif()

# ── Dear ImGui (internal, not exposed to consumers) ──────────────────────────
#
# ImGui is fetched and compiled as a PRIVATE dependency of SNFWidgets.
# Its headers are NOT added to SNFWidgets' public include path, so consumers
# do not need (and should not) include imgui.h.  The content name
# `snf_imgui` is intentionally different from the common `imgui` to avoid
# conflicts when a parent project also declares its own ImGui via FetchContent.
FetchContent_Declare(
    snf_imgui
    GIT_REPOSITORY https://github.com/ocornut/imgui.git
    GIT_TAG        v1.92.7
    GIT_SHALLOW    TRUE
)
FetchContent_GetProperties(snf_imgui)
if(NOT snf_imgui_POPULATED)
    FetchContent_Populate(snf_imgui)
endif()
# snf_imgui_SOURCE_DIR is now set.

# ── GLFW (desktop only) ───────────────────────────────────────────────────────
#
# On Emscripten the contrib.glfw3 port is used instead (injected via
# --use-port=contrib.glfw3 compile/link flags; no CMake target is needed).
# On desktop we fetch GLFW as a static library via FetchContent.
if(NOT EMSCRIPTEN AND NOT SNF_WIDGETS_HEADLESS)
    # Auto-detect wayland-scanner availability for Wayland support.
    # If wayland-scanner is not found (e.g., on WSL2 with X11 only),
    # disable GLFW_BUILD_WAYLAND to avoid build errors.
    find_program(WAYLAND_SCANNER_EXECUTABLE NAMES wayland-scanner)
    if(WAYLAND_SCANNER_EXECUTABLE)
        set(GLFW_BUILD_WAYLAND ON CACHE BOOL "" FORCE)
        message(STATUS "wayland-scanner found: enabling GLFW Wayland support")
    else()
        set(GLFW_BUILD_WAYLAND OFF CACHE BOOL "" FORCE)
        message(STATUS "wayland-scanner not found: disabling GLFW Wayland support (X11 will be used)")
    endif()

    set(GLFW_BUILD_DOCS     OFF CACHE BOOL "" FORCE)
    set(GLFW_BUILD_TESTS    OFF CACHE BOOL "" FORCE)
    set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(GLFW_INSTALL        OFF CACHE BOOL "" FORCE)

    FetchContent_Declare(
        snf_glfw
        GIT_REPOSITORY https://github.com/glfw/glfw.git
        GIT_TAG        3.4
        GIT_SHALLOW    TRUE
    )
    FetchContent_MakeAvailable(snf_glfw)

    find_package(OpenGL REQUIRED)
endif()

# ── Internal ImGui static library ────────────────────────────────────────────
# Not installed, not exported.
add_library(SNFWidgets_imgui STATIC
    ${snf_imgui_SOURCE_DIR}/imgui.cpp
    ${snf_imgui_SOURCE_DIR}/imgui_demo.cpp
    ${snf_imgui_SOURCE_DIR}/imgui_draw.cpp
    ${snf_imgui_SOURCE_DIR}/imgui_tables.cpp
    ${snf_imgui_SOURCE_DIR}/imgui_widgets.cpp
)
if(NOT SNF_WIDGETS_HEADLESS)
    target_sources(SNFWidgets_imgui PRIVATE
        ${snf_imgui_SOURCE_DIR}/backends/imgui_impl_glfw.cpp
        ${snf_imgui_SOURCE_DIR}/backends/imgui_impl_opengl3.cpp
    )
endif()

# PUBLIC so that SNFWidgets' own .cpp files can #include "imgui.h" etc.
target_include_directories(SNFWidgets_imgui PUBLIC
    ${snf_imgui_SOURCE_DIR}
    ${snf_imgui_SOURCE_DIR}/backends
)

target_compile_features(SNFWidgets_imgui PUBLIC cxx_std_17)

# Disable file I/O helpers that are incompatible with -sNO_FILESYSTEM=1.
target_compile_definitions(SNFWidgets_imgui PUBLIC IMGUI_DISABLE_FILE_FUNCTIONS)

if(EMSCRIPTEN)
    # The contrib.glfw3 Emscripten port provides <GLFW/glfw3.h> at compile
    # time; imgui_impl_glfw.cpp needs it.
    target_compile_options(SNFWidgets_imgui PRIVATE --use-port=contrib.glfw3)
elseif(NOT SNF_WIDGETS_HEADLESS)
    # Desktop: GLFW headers come from the fetched glfw target.
    # OpenGL::GL provides the system libGL.so for linking.
    target_link_libraries(SNFWidgets_imgui PRIVATE glfw OpenGL::GL)
endif()

# ── Dear ImGui Test Engine (tests only) ──────────────────────────────────────
#
# Drives the widgets through real mouse and keyboard input, without a display.
# It compiles ImGui with test hooks, so it is off unless requested.
# The tag must match the Dear ImGui tag above.
option(SNF_WIDGETS_TEST_ENGINE "Build SNFWidgets tests based on Dear ImGui Test Engine" OFF)
if(SNF_WIDGETS_TEST_ENGINE)
    FetchContent_Declare(
        snf_imgui_test_engine
        GIT_REPOSITORY https://github.com/ocornut/imgui_test_engine.git
        GIT_TAG        v1.92.7
        GIT_SHALLOW    TRUE
    )
    FetchContent_GetProperties(snf_imgui_test_engine)
    if(NOT snf_imgui_test_engine_POPULATED)
        FetchContent_Populate(snf_imgui_test_engine)
    endif()
    set(SNF_TE_DIR "${snf_imgui_test_engine_SOURCE_DIR}/imgui_test_engine")

    find_package(Threads REQUIRED)
    target_sources(SNFWidgets_imgui PRIVATE
        ${SNF_TE_DIR}/imgui_capture_tool.cpp
        ${SNF_TE_DIR}/imgui_te_context.cpp
        ${SNF_TE_DIR}/imgui_te_coroutine.cpp
        ${SNF_TE_DIR}/imgui_te_engine.cpp
        ${SNF_TE_DIR}/imgui_te_exporters.cpp
        ${SNF_TE_DIR}/imgui_te_perftool.cpp
        ${SNF_TE_DIR}/imgui_te_ui.cpp
        ${SNF_TE_DIR}/imgui_te_utils.cpp
    )
    target_include_directories(SNFWidgets_imgui PUBLIC ${snf_imgui_test_engine_SOURCE_DIR})
    target_compile_definitions(SNFWidgets_imgui PUBLIC
        IMGUI_ENABLE_TEST_ENGINE
        IMGUI_TEST_ENGINE_ENABLE_COROUTINE_STDTHREAD_IMPL=1
        IMGUI_TEST_ENGINE_ENABLE_STD_FUNCTION=1
        IMGUI_TEST_ENGINE_ENABLE_CAPTURE=0
    )
    target_link_libraries(SNFWidgets_imgui PRIVATE Threads::Threads)
endif()

# ── SNFWidgets library ────────────────────────────────────────────────────────
set(SRC_DIR "${CMAKE_CURRENT_SOURCE_DIR}/src")
set(SNFWIDGETS_DIR "${SRC_DIR}/SNFWidgets")

add_library(SNFWidgets STATIC)

target_sources(SNFWidgets
    PRIVATE
        "${SNFWIDGETS_DIR}/Widget.cpp"
        "${SNFWIDGETS_DIR}/Layout.cpp"
        "${SNFWIDGETS_DIR}/LayoutEngine.cpp"
        "${SNFWIDGETS_DIR}/LayoutCheck.cpp"
        "${SNFWIDGETS_DIR}/Tabs.cpp"
        "${SNFWIDGETS_DIR}/ScrollArea.cpp"
        "${SNFWIDGETS_DIR}/Splitter.cpp"
        "${SNFWIDGETS_DIR}/StackedWidget.cpp"
        "${SNFWIDGETS_DIR}/Window.cpp"
        "${SNFWIDGETS_DIR}/MessageBox.cpp"
        "${SNFWIDGETS_DIR}/PushButton.cpp"
        "${SNFWIDGETS_DIR}/ImGuiDemoWindow.cpp"
        "${SNFWIDGETS_DIR}/Label.cpp"
        "${SNFWIDGETS_DIR}/CheckBox.cpp"
        "${SNFWIDGETS_DIR}/RadioButton.cpp"
        "${SNFWIDGETS_DIR}/Slider.cpp"
        "${SNFWIDGETS_DIR}/SpinBox.cpp"
        "${SNFWIDGETS_DIR}/LineEdit.cpp"
        "${SNFWIDGETS_DIR}/TextEdit.cpp"
        "${SNFWIDGETS_DIR}/ComboBox.cpp"
        "${SNFWIDGETS_DIR}/ProgressBar.cpp"
        "${SNFWIDGETS_DIR}/TableView.cpp"
        "${SNFWIDGETS_DIR}/DataWidgetMapper.cpp"
        "${SNFWIDGETS_DIR}/FileSaveButton.cpp"
        "${SNFWIDGETS_DIR}/FileOpenButton.cpp"
    PUBLIC
        FILE_SET HEADERS
        BASE_DIRS "${SRC_DIR}"
        FILES
            "${SNFWIDGETS_DIR}/Widget.h"
            "${SNFWIDGETS_DIR}/Layout.h"
            "${SNFWIDGETS_DIR}/LayoutCheck.h"
            "${SNFWIDGETS_DIR}/LayoutEngine.h"
            "${SNFWIDGETS_DIR}/Tabs.h"
            "${SNFWIDGETS_DIR}/ScrollArea.h"
            "${SNFWIDGETS_DIR}/Splitter.h"
            "${SNFWIDGETS_DIR}/StackedWidget.h"
            "${SNFWIDGETS_DIR}/Window.h"
            "${SNFWIDGETS_DIR}/MessageBox.h"
            "${SNFWIDGETS_DIR}/PushButton.h"
            "${SNFWIDGETS_DIR}/ImGuiDemoWindow.h"
            "${SNFWIDGETS_DIR}/Label.h"
            "${SNFWIDGETS_DIR}/CheckBox.h"
            "${SNFWIDGETS_DIR}/RadioButton.h"
            "${SNFWIDGETS_DIR}/Slider.h"
            "${SNFWIDGETS_DIR}/SpinBox.h"
            "${SNFWIDGETS_DIR}/LineEdit.h"
            "${SNFWIDGETS_DIR}/TextEdit.h"
            "${SNFWIDGETS_DIR}/ComboBox.h"
            "${SNFWIDGETS_DIR}/ProgressBar.h"
            "${SNFWIDGETS_DIR}/TableView.h"
            "${SNFWIDGETS_DIR}/DataWidgetMapper.h"
            "${SNFWIDGETS_DIR}/FileSaveButton.h"
            "${SNFWIDGETS_DIR}/FileOpenButton.h"
)

# The window layer: the only code that uses GLFW and OpenGL.
if(NOT SNF_WIDGETS_HEADLESS)
    target_sources(SNFWidgets
        PRIVATE
            "${SNFWIDGETS_DIR}/ApplicationNode.cpp"
        PUBLIC
            FILE_SET HEADERS
            BASE_DIRS "${SRC_DIR}"
            FILES
                "${SNFWIDGETS_DIR}/ApplicationNode.h"
                "${SNFWIDGETS_DIR}/WebApplicationNode.h"
    )
endif()

target_include_directories(SNFWidgets
    PUBLIC
        $<BUILD_INTERFACE:${SRC_DIR}>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)

target_link_libraries(SNFWidgets
    PUBLIC  SNFCore
    PRIVATE SNFWidgets_imgui   # imgui is implementation-private
)

target_compile_features(SNFWidgets PUBLIC cxx_std_17)

if(EMSCRIPTEN)
    # --use-port=contrib.glfw3 must appear in both compile and link flags:
    #   PRIVATE compile: SNFWidgets' own .cpp files (#include <GLFW/glfw3.h>)
    #   INTERFACE compile + link: propagated to any executable that links SNFWidgets
    target_compile_options(SNFWidgets
        PRIVATE    --use-port=contrib.glfw3
        INTERFACE  --use-port=contrib.glfw3
    )
    target_link_options(SNFWidgets INTERFACE
        --use-port=contrib.glfw3
        -sWASM=1
        -sALLOW_MEMORY_GROWTH=1
        -sFULL_ES3=1
        -sMIN_WEBGL_VERSION=2
        -sMAX_WEBGL_VERSION=2
    )
elseif(NOT SNF_WIDGETS_HEADLESS)
    # Desktop: link GLFW and OpenGL.  PRIVATE keeps them out of the public
    # interface (consumers do not need GLFW headers in their own code).
    target_link_libraries(SNFWidgets PRIVATE glfw OpenGL::GL)
endif()

add_library(SNFWidgets::SNFWidgets ALIAS SNFWidgets)

# The screens of the examples, without a window or an event loop around them.
# The examples run them in the application loop, and the tests check them
# with checkLayout(), so they need no GLFW or display.
if(SNF_ENABLE_EXAMPLES OR SNF_ENABLE_TESTS)
    set(SNF_EXAMPLE_SCREENS_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../examples/widgets/screens")
    if(EXISTS "${SNF_EXAMPLE_SCREENS_DIR}/ExampleScreens.h")
        add_library(SNFWidgetsExampleScreens STATIC
            ${SNF_EXAMPLE_SCREENS_DIR}/echo_client_screen.cpp
            ${SNF_EXAMPLE_SCREENS_DIR}/layouts_screen.cpp
            ${SNF_EXAMPLE_SCREENS_DIR}/scroll_area_screen.cpp
            ${SNF_EXAMPLE_SCREENS_DIR}/splitter_screen.cpp
            ${SNF_EXAMPLE_SCREENS_DIR}/stacked_widget_screen.cpp
            ${SNF_EXAMPLE_SCREENS_DIR}/table_model_screen.cpp
            ${SNF_EXAMPLE_SCREENS_DIR}/tabs_screen.cpp
        )
        target_include_directories(SNFWidgetsExampleScreens PUBLIC ${SNF_EXAMPLE_SCREENS_DIR})
        target_link_libraries(SNFWidgetsExampleScreens PUBLIC SNFWidgets SNFNetwork)
        target_compile_options(SNFWidgetsExampleScreens PRIVATE -Wall -Wextra)
    endif()
endif()

# ── Examples ─────────────────────────────────────────────────────────────────
# Examples are only built when SimplyNodeFramework is the top-level project.
# When this file is consumed as a subdirectory (e.g. from standalone/ or via
# FetchContent) PROJECT_IS_TOP_LEVEL is FALSE and the examples are skipped,
# so that external consumers do not get unwanted build targets.
#
# Note: lib/Widgets/examples/standalone/ is intentionally NOT added here;
# it is a self-contained project meant to be built independently.
if(NOT DEFINED SNF_ENABLE_EXAMPLES)
    option(SNF_ENABLE_EXAMPLES "Build SimplyNodeFramework examples" ${PROJECT_IS_TOP_LEVEL})
endif()

if(SNF_ENABLE_EXAMPLES AND PROJECT_IS_TOP_LEVEL AND NOT SNF_WIDGETS_HEADLESS AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/examples/CMakeLists.txt")
    add_subdirectory(examples)
endif()

if(SNF_ENABLE_TESTS)
    add_subdirectory(test)
endif()
