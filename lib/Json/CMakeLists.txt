cmake_minimum_required(VERSION 3.26)

include(FetchContent)

# nlohmann/json is header-only and private to SNFJson: only its include/ folder is needed.
# - Installed in the system (nlohmann_json >= 3.12, CMake package): used as is, nothing is downloaded.
# - Otherwise the release tarball (json.tar.xz, ~115 KB: headers and CMake files only), checked with SHA256.
#   Not a git clone of the repository: that brings its whole history and test data (hundreds of MB).
# A project that already declared nlohmann_json with FetchContent keeps its own declaration (the first one wins).
find_package(nlohmann_json 3.12 CONFIG QUIET)
if (nlohmann_json_FOUND)
    get_target_property(SNF_NLOHMANN_JSON_INCLUDE nlohmann_json::nlohmann_json INTERFACE_INCLUDE_DIRECTORIES)
    message(STATUS "SNFJson: nlohmann_json ${nlohmann_json_VERSION} of the system")
else ()
    FetchContent_Declare(
        nlohmann_json
        URL https://github.com/nlohmann/json/releases/download/v3.12.0/json.tar.xz
        URL_HASH SHA256=42f6e95cad6ec532fd372391373363b62a14af6d771056dbfc86160e6dfff7aa
        DOWNLOAD_EXTRACT_TIMESTAMP ON
    )
    FetchContent_MakeAvailable(nlohmann_json)
    set(SNF_NLOHMANN_JSON_INCLUDE "${nlohmann_json_SOURCE_DIR}/include")
endif ()

set(SRC_DIR "${CMAKE_CURRENT_SOURCE_DIR}/src")
set(SNFJSON_DIR "${SRC_DIR}/SNFJson")

add_library(SNFJson STATIC)

target_sources(SNFJson
    PRIVATE
        "${SNFJSON_DIR}/JsonArray.cpp"
        "${SNFJSON_DIR}/JsonDocument.cpp"
        "${SNFJSON_DIR}/JsonObject.cpp"
        "${SNFJSON_DIR}/JsonParseError.cpp"
        "${SNFJSON_DIR}/JsonValue.cpp"
        "${SNFJSON_DIR}/JsonVariant.cpp"
    PUBLIC
        FILE_SET HEADERS
        BASE_DIRS "${SRC_DIR}"
        FILES
            "${SNFJSON_DIR}/JsonArray.h"
            "${SNFJSON_DIR}/JsonDocument.h"
            "${SNFJSON_DIR}/JsonObject.h"
            "${SNFJSON_DIR}/JsonParseError.h"
            "${SNFJSON_DIR}/JsonValue.h"
            "${SNFJSON_DIR}/JsonVariant.h"
)

target_link_libraries(SNFJson
    PUBLIC
        SNFCore
)

target_include_directories(SNFJson
    PUBLIC
        $<BUILD_INTERFACE:${SRC_DIR}>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
    PRIVATE
        "${SNF_NLOHMANN_JSON_INCLUDE}"
)

target_compile_features(SNFJson PUBLIC cxx_std_17)

add_library(SNFJson::SNFJson ALIAS SNFJson)

install(TARGETS SNFJson
    EXPORT SNFJsonTargets
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    FILE_SET HEADERS DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
)

install(
    EXPORT SNFJsonTargets
    FILE SNFJsonTargets.cmake
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/SNFJson
)

if(SNF_ENABLE_TESTS)
    add_subdirectory(test)
endif()
