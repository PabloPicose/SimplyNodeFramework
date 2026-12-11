cmake_minimum_required(VERSION 3.26)

set(SRC_DIR "${CMAKE_CURRENT_SOURCE_DIR}/src")
set(SNFHTTPCLIENT_DIR "${SRC_DIR}/SNFHttpClient")

add_library(SNFHttpClient STATIC)

target_sources(SNFHttpClient
    PRIVATE
        "${SNFHTTPCLIENT_DIR}/HttpClient.cpp"
        "${SNFHTTPCLIENT_DIR}/HttpResponseParser.cpp"
    PUBLIC
        FILE_SET HEADERS
        BASE_DIRS "${SRC_DIR}"
        FILES
            "${SNFHTTPCLIENT_DIR}/HttpClient.h"
            "${SNFHTTPCLIENT_DIR}/HttpResponseParser.h"
)

# SNFHttpServer provides HttpResponse.
target_link_libraries(SNFHttpClient
    PUBLIC
        SNFCore
        SNFNetwork
        SNFHttpServer
)

target_include_directories(SNFHttpClient
    PUBLIC
        $<BUILD_INTERFACE:${SRC_DIR}>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)

target_compile_features(SNFHttpClient PUBLIC cxx_std_17)

add_library(SNFHttpClient::SNFHttpClient ALIAS SNFHttpClient)

install(TARGETS SNFHttpClient
    EXPORT SNFHttpClientTargets
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    FILE_SET HEADERS DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
)

install(
    EXPORT SNFHttpClientTargets
    FILE SNFHttpClientTargets.cmake
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/SNFHttpClient
)

if(SNF_ENABLE_TESTS)
    add_subdirectory(test)
endif()
