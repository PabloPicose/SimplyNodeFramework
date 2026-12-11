add_executable(SNFHttpClientTests
    HttpClientTests.cpp
)

target_link_libraries(SNFHttpClientTests
    PRIVATE
        SNFHttpClient
        GTest::gtest_main
)

include(GoogleTest)
gtest_discover_tests(SNFHttpClientTests TEST_PREFIX "SNFHttpClientTests.")
