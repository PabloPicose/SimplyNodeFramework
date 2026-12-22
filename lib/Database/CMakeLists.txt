cmake_minimum_required(VERSION 3.26)

set(SRC_DIR "${CMAKE_CURRENT_SOURCE_DIR}/src")
set(SNFDATABASE_DIR "${SRC_DIR}/SNFDatabase")

add_library(SNFDatabase STATIC)

set(SNFDATABASE_SOURCES
    "${SNFDATABASE_DIR}/SqlConnectionPool.cpp"
    "${SNFDATABASE_DIR}/SqlDatabase.cpp"
    "${SNFDATABASE_DIR}/SqlQuery.cpp"
    "${SNFDATABASE_DIR}/SqlTableModel.cpp"
)

set(SNFDATABASE_HEADERS
    "${SNFDATABASE_DIR}/SqlConnectionPool.h"
    "${SNFDATABASE_DIR}/SqlDatabase.h"
    "${SNFDATABASE_DIR}/SqlDatabaseProvider.h"
    "${SNFDATABASE_DIR}/SqlQuery.h"
    "${SNFDATABASE_DIR}/SqlTableModel.h"
)

if(SNF_ENABLE_SQLITE)
    if(SNF_SQLITE_STATIC)
        # Part of SNFDatabase itself: one library to link and nothing else to install or export.
        enable_language(C)
        find_package(Threads REQUIRED)
        include(FetchContent)
        # SQLite 3.55.0
        FetchContent_Declare(snf_sqlite
            URL https://www.sqlite.org/2026/sqlite-amalgamation-3550000.zip
            URL_HASH SHA3_256=d1ae05ff834bde94ce8d795034d3727ea12fae09711b96703539ba580b824214
            DOWNLOAD_EXTRACT_TIMESTAMP ON
        )
        FetchContent_MakeAvailable(snf_sqlite)
        list(APPEND SNFDATABASE_SOURCES "${snf_sqlite_SOURCE_DIR}/sqlite3.c")
        # For who uses SqliteDatabase::handle(): the header of the same SQLite.
        target_include_directories(SNFDatabase SYSTEM PUBLIC
            $<BUILD_INTERFACE:${snf_sqlite_SOURCE_DIR}>
            $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}/SNFDatabase/sqlite>
        )
        install(FILES "${snf_sqlite_SOURCE_DIR}/sqlite3.h"
            DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/SNFDatabase/sqlite
        )
        target_link_libraries(SNFDatabase PRIVATE Threads::Threads ${CMAKE_DL_LIBS})
        if(UNIX)
            target_link_libraries(SNFDatabase PRIVATE m)
        endif()
    else()
        find_package(SQLite3 QUIET)
        # CMake's FindSQLite3 names its imported target SQLite::SQLite3 (it honours SQLite3_LIBRARY, e.g. a static
        # libsqlite3.a). Use it before falling back to pkg-config.
        if(TARGET SQLite::SQLite3 AND NOT TARGET SQLite3::SQLite3)
            add_library(SQLite3::SQLite3 ALIAS SQLite::SQLite3)
        endif()
        if(NOT TARGET SQLite3::SQLite3)
            # Fallback: some distros ship a SQLite3Config.cmake that sets SQLite3_FOUND
            # but does not define the imported target. Use pkg-config to fill the gap.
            find_package(PkgConfig REQUIRED)
            pkg_check_modules(SQLITE3_PC REQUIRED IMPORTED_TARGET sqlite3)
            add_library(_SNFSQLite3 INTERFACE)
            target_link_libraries(_SNFSQLite3 INTERFACE PkgConfig::SQLITE3_PC)
            add_library(SQLite3::SQLite3 ALIAS _SNFSQLite3)
        endif()
        target_link_libraries(SNFDatabase PRIVATE SQLite3::SQLite3)
    endif()

    list(APPEND SNFDATABASE_SOURCES
        "${SNFDATABASE_DIR}/SqliteDatabase.cpp"
    )

    list(APPEND SNFDATABASE_HEADERS
        "${SNFDATABASE_DIR}/SqliteDatabase.h"
    )

    target_compile_definitions(SNFDatabase PUBLIC SNF_ENABLE_SQLITE)
endif()

if(SNF_ENABLE_MYSQL)
    find_package(PkgConfig REQUIRED)
    foreach(_snf_mysql_pc mysqlclient libmariadb mariadb)
        pkg_check_modules(MYSQLCLIENT IMPORTED_TARGET ${_snf_mysql_pc})
        if(MYSQLCLIENT_FOUND)
            # For SNFDatabaseConfig.cmake: whoever uses the installed library needs the same client library.
            set(SNF_MYSQL_PC_MODULE "${_snf_mysql_pc}" CACHE INTERNAL "pkg-config module of the MySQL client library")
            break()
        endif()
    endforeach()
    if(NOT MYSQLCLIENT_FOUND)
        message(FATAL_ERROR "SNF_ENABLE_MYSQL is ON but no MySQL/MariaDB client library was found (tried: mysqlclient, libmariadb, mariadb)")
    endif()

    list(APPEND SNFDATABASE_SOURCES
        "${SNFDATABASE_DIR}/MySqlDatabase.cpp"
    )

    list(APPEND SNFDATABASE_HEADERS
        "${SNFDATABASE_DIR}/MySqlDatabase.h"
        "${SNFDATABASE_DIR}/MySqlDatabaseManager.h"
    )

    target_compile_definitions(SNFDatabase PUBLIC SNF_ENABLE_MYSQL)
    target_link_libraries(SNFDatabase PRIVATE PkgConfig::MYSQLCLIENT)
endif()

target_sources(SNFDatabase
    PRIVATE
        ${SNFDATABASE_SOURCES}
    PUBLIC
        FILE_SET HEADERS
        BASE_DIRS "${SRC_DIR}"
        FILES
            ${SNFDATABASE_HEADERS}
)

target_link_libraries(SNFDatabase
    PUBLIC
        SNFCore
)

target_include_directories(SNFDatabase
    PUBLIC
        $<BUILD_INTERFACE:${SRC_DIR}>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)

target_compile_features(SNFDatabase PUBLIC cxx_std_17)

add_library(SNFDatabase::SNFDatabase ALIAS SNFDatabase)

install(TARGETS SNFDatabase
    EXPORT SNFDatabaseTargets
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    FILE_SET HEADERS DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
)

# _SNFSQLite3 is created on distros where find_package(SQLite3) does not
# produce an imported target; it must be in the same export set as SNFDatabase.
if(TARGET _SNFSQLite3)
    install(TARGETS _SNFSQLite3
        EXPORT SNFDatabaseTargets
    )
endif()

install(
    EXPORT SNFDatabaseTargets
    FILE SNFDatabaseTargets.cmake
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/SNFDatabase
)

if(SNF_ENABLE_TESTS AND (SNF_ENABLE_SQLITE OR SNF_ENABLE_MYSQL))
    add_subdirectory(test)
endif()
