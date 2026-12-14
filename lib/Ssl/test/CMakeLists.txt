add_executable(SNFSslTests
    "${CMAKE_CURRENT_SOURCE_DIR}/SslSocketTests.cpp"
)

target_link_libraries(SNFSslTests
    PRIVATE
        SNFSsl
        OpenSSL::SSL
        OpenSSL::Crypto
        GTest::gtest_main
)

include(GoogleTest)
gtest_discover_tests(SNFSslTests TEST_PREFIX "SNFSslTests.")
