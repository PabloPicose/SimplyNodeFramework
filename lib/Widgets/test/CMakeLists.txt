add_executable(SNFWidgetsTests
    WidgetTests.cpp
    LabelTests.cpp
    PushButtonTests.cpp
    LayoutTests.cpp
    LayoutCheckTests.cpp
    TabsTests.cpp
    ScrollAreaTests.cpp
    SplitterTests.cpp
    WindowTests.cpp
    MinimumSizeTests.cpp
    QtParityTests.cpp
    SizePolicyTests.cpp
    LayoutEngineTests.cpp
    LayoutPolicyTests.cpp
    MessageBoxTests.cpp
    CheckBoxTests.cpp
    RadioButtonTests.cpp
    SliderTests.cpp
    SpinBoxTests.cpp
    LineEditTests.cpp
    TextEditTests.cpp
    ComboBoxTests.cpp
    ProgressBarTests.cpp
    TableViewTests.cpp
    DataWidgetMapperTests.cpp
)

target_link_libraries(SNFWidgetsTests
    PRIVATE
        SNFWidgets
        GTest::gtest_main
)
if(TARGET SNFWidgetsExampleScreens)
    target_link_libraries(SNFWidgetsTests PRIVATE SNFWidgetsExampleScreens)
    target_sources(SNFWidgetsTests PRIVATE ExampleScreenTests.cpp)
endif()

target_compile_definitions(SNFWidgetsTests
    PRIVATE
        SNF_WIDGETS_SRC_DIR="${SRC_DIR}/SNFWidgets"
)

target_include_directories(SNFWidgetsTests
    PRIVATE
        ${snf_imgui_SOURCE_DIR}
)

if(SNF_WIDGETS_TEST_ENGINE)
    target_sources(SNFWidgetsTests
        PRIVATE
            CheckBoxUiTests.cpp
            LineEditUiTests.cpp
    )
    # The test engine headers need the same compile definitions as ImGui itself.
    target_link_libraries(SNFWidgetsTests PRIVATE SNFWidgets_imgui)
endif()

include(GoogleTest)
gtest_discover_tests(SNFWidgetsTests TEST_PREFIX "SNFWidgetsTests.")
