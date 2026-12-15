add_executable(SNFSslTests
    "${CMAKE_CURRENT_SOURCE_DIR}/SslSocketTests.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SslServerTests.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SslProtocolTests.cpp"
)

target_link_libraries(SNFSslTests
    PRIVATE
        SNFSsl
        SNFHttpServer
        SNFWebSocket
        OpenSSL::SSL
        OpenSSL::Crypto
        GTest::gtest_main
)

include(GoogleTest)
gtest_discover_tests(SNFSslTests TEST_PREFIX "SNFSslTests.")
