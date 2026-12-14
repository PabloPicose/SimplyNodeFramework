cmake_minimum_required(VERSION 3.26)

set(SRC_DIR "${CMAKE_CURRENT_SOURCE_DIR}/src")
set(SNFSSL_DIR "${SRC_DIR}/SNFSsl")

find_package(OpenSSL 1.1.1 REQUIRED)

add_library(SNFSsl STATIC)

target_sources(SNFSsl
    PRIVATE
        "${SNFSSL_DIR}/SslCertificate.cpp"
        "${SNFSSL_DIR}/SslKey.cpp"
        "${SNFSSL_DIR}/SslServer.cpp"
        "${SNFSSL_DIR}/SslSocket.cpp"
    PUBLIC
        FILE_SET HEADERS
        BASE_DIRS "${SRC_DIR}"
        FILES
            "${SNFSSL_DIR}/SslCertificate.h"
            "${SNFSSL_DIR}/SslConfiguration.h"
            "${SNFSSL_DIR}/SslError.h"
            "${SNFSSL_DIR}/SslKey.h"
            "${SNFSSL_DIR}/SslServer.h"
            "${SNFSSL_DIR}/SslSocket.h"
)

target_link_libraries(SNFSsl
    PUBLIC
        SNFCore
        SNFNetwork
    PRIVATE
        OpenSSL::SSL
        OpenSSL::Crypto
)

target_include_directories(SNFSsl
    PUBLIC
        $<BUILD_INTERFACE:${SRC_DIR}>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)

target_compile_features(SNFSsl PUBLIC cxx_std_17)

add_library(SNFSsl::SNFSsl ALIAS SNFSsl)

install(TARGETS SNFSsl
    EXPORT SNFSslTargets
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    FILE_SET HEADERS DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
)

install(
    EXPORT SNFSslTargets
    FILE SNFSslTargets.cmake
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/SNFSsl
)

if(SNF_ENABLE_TESTS)
    add_subdirectory(test)
endif()
