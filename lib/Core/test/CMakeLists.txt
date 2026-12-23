cmake_minimum_required(VERSION 3.26)

add_executable(SNFCoreTests
    CoreTests.cpp
    ConnectionTests.cpp
    AsyncResultTests.cpp
    TimerTests.cpp
    ManualTimeTests.cpp
    CommandLineParserTests.cpp
    IniParserTests.cpp
    CsvParserTests.cpp
    AbstractTableModelTests.cpp
    VariantTests.cpp
    RunnableTests.cpp
    ThreadPoolTests.cpp
    TaskPoolTests.cpp
    AsyncTaskSequenceTests.cpp
    PooledNodeTests.cpp
    FileTests.cpp
    TempFileTests.cpp
    ByteArrayTests.cpp
    SpanTests.cpp
    ResultTests.cpp
    LoggingTests.cpp
    LoggingStandaloneTests.cpp
    RotatingFileLogSinkTests.cpp
    ProcessTests.cpp
    ThreadStorageTests.cpp
    TimeLapseTests.cpp
    EventLoopTests.cpp
    UnixSignalTests.cpp
    DeferredDeleteTests.cpp
    ReparentTests.cpp
    HandoffTests.cpp
    IODeviceTests.cpp
    ResourceFailureTests.cpp
    ../../../test/support/SyscallFailure.cpp
)

target_include_directories(SNFCoreTests PRIVATE ../../../test/support)

target_link_libraries(SNFCoreTests
    PRIVATE
        SNFCore
        GTest::gtest_main
)

include(GoogleTest)
gtest_discover_tests(SNFCoreTests TEST_PREFIX "SNFCoreTests.")
