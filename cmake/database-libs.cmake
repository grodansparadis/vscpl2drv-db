# database-libs.cmake
#
# Finds the database client libraries. Each database can be turned on or
# off; AUTO builds it when its library is found.
#
#   VSCPL2DRV_DB_SQLITE      ON   SQLite 3 (the system library, else the
#                                 bundled amalgamation if VSCPL2DRV_DB_BUNDLED_SQLITE)
#   VSCPL2DRV_DB_POSTGRESQL  AUTO PostgreSQL (libpq)
#   VSCPL2DRV_DB_MARIADB     AUTO MariaDB and MySQL (MariaDB Connector/C or libmysqlclient)
#   VSCPL2DRV_DB_ODBC        AUTO Microsoft SQL Server through ODBC (unixODBC or iODBC
#                                 on Linux/macOS, built in on Windows)
#
# Sets VSCPDB_LIBS (link libraries), VSCPDB_DEFINES and VSCPDB_BACKEND_SOURCES.

include(FetchContent)

set(VSCPL2DRV_DB_SQLITE ON CACHE BOOL "Build with SQLite 3 support")
set(VSCPL2DRV_DB_BUNDLED_SQLITE ON CACHE BOOL "Build SQLite from its amalgamation when the system has none")
set(VSCPL2DRV_DB_POSTGRESQL AUTO CACHE STRING "Build with PostgreSQL support (ON, OFF or AUTO)")
set(VSCPL2DRV_DB_MARIADB AUTO CACHE STRING "Build with MariaDB/MySQL support (ON, OFF or AUTO)")
set(VSCPL2DRV_DB_ODBC AUTO CACHE STRING "Build with MSSQL (ODBC) support (ON, OFF or AUTO)")
foreach(_opt VSCPL2DRV_DB_POSTGRESQL VSCPL2DRV_DB_MARIADB VSCPL2DRV_DB_ODBC)
  set_property(CACHE ${_opt} PROPERTY STRINGS ON OFF AUTO)
endforeach()

set(VSCPDB_LIBS)
set(VSCPDB_DEFINES)
set(VSCPDB_BACKEND_SOURCES)
set(VSCPDB_BACKENDS_BUILT)

# ---- SQLite ----
if(VSCPL2DRV_DB_SQLITE)
  find_package(SQLite3 QUIET)
  if(SQLite3_FOUND)
    list(APPEND VSCPDB_LIBS SQLite::SQLite3)
    set(_sqlite_how "system ${SQLite3_VERSION}")
  elseif(VSCPL2DRV_DB_BUNDLED_SQLITE)
    # The official amalgamation of SQLite 3.50.4 (one C file); update URL and
    # hash together (sha256sum of the zip)
    set(_opts)
    if(NOT CMAKE_VERSION VERSION_LESS "3.24")
      list(APPEND _opts DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
    endif()
    FetchContent_Declare(sqlite_amalgamation
      URL https://www.sqlite.org/2025/sqlite-amalgamation-3500400.zip
      URL_HASH SHA256=1d3049dd0f830a025a53105fc79fd2ab9431aea99e137809d064d8ee8356b032
      ${_opts})
    FetchContent_GetProperties(sqlite_amalgamation)
    if(NOT sqlite_amalgamation_POPULATED)
      FetchContent_Populate(sqlite_amalgamation)
    endif()
    add_library(vscpdb_sqlite3 STATIC "${sqlite_amalgamation_SOURCE_DIR}/sqlite3.c")
    target_include_directories(vscpdb_sqlite3 PUBLIC "${sqlite_amalgamation_SOURCE_DIR}")
    target_compile_definitions(vscpdb_sqlite3 PRIVATE SQLITE_THREADSAFE=1 SQLITE_OMIT_LOAD_EXTENSION)
    set_target_properties(vscpdb_sqlite3 PROPERTIES POSITION_INDEPENDENT_CODE ON
                          C_VISIBILITY_PRESET hidden)
    if(UNIX)
      find_package(Threads REQUIRED)
      target_link_libraries(vscpdb_sqlite3 PUBLIC Threads::Threads ${CMAKE_DL_LIBS} m)
    endif()
    list(APPEND VSCPDB_LIBS vscpdb_sqlite3)
    set(_sqlite_how "bundled amalgamation")
  else()
    message(FATAL_ERROR "SQLite 3 not found: install it (libsqlite3-dev), set VSCPL2DRV_DB_BUNDLED_SQLITE=ON or VSCPL2DRV_DB_SQLITE=OFF")
  endif()
  list(APPEND VSCPDB_DEFINES VSCPL2DRV_DB_WITH_SQLITE)
  list(APPEND VSCPDB_BACKEND_SOURCES ${CMAKE_SOURCE_DIR}/src/backends/sqlite.cpp)
  list(APPEND VSCPDB_BACKENDS_BUILT "SQLite (${_sqlite_how})")
endif()

# ---- PostgreSQL ----
if(NOT VSCPL2DRV_DB_POSTGRESQL STREQUAL "OFF")
  find_package(PostgreSQL QUIET)
  if(PostgreSQL_FOUND)
    list(APPEND VSCPDB_LIBS PostgreSQL::PostgreSQL)
    list(APPEND VSCPDB_DEFINES VSCPL2DRV_DB_WITH_POSTGRESQL)
    list(APPEND VSCPDB_BACKEND_SOURCES ${CMAKE_SOURCE_DIR}/src/backends/postgresql.cpp)
    list(APPEND VSCPDB_BACKENDS_BUILT "PostgreSQL (libpq ${PostgreSQL_VERSION_STRING})")
  elseif(VSCPL2DRV_DB_POSTGRESQL STREQUAL "ON")
    message(FATAL_ERROR "PostgreSQL client library (libpq) not found: install libpq-dev or set VSCPL2DRV_DB_POSTGRESQL=OFF")
  endif()
endif()

# ---- MariaDB / MySQL ----
if(NOT VSCPL2DRV_DB_MARIADB STREQUAL "OFF")
  find_package(PkgConfig QUIET)
  if(PkgConfig_FOUND)
    pkg_check_modules(MARIADB_PC QUIET IMPORTED_TARGET libmariadb)
    if(NOT MARIADB_PC_FOUND)
      pkg_check_modules(MARIADB_PC QUIET IMPORTED_TARGET mysqlclient)
    endif()
  endif()
  if(MARIADB_PC_FOUND)
    list(APPEND VSCPDB_LIBS PkgConfig::MARIADB_PC)
    set(_mariadb_found TRUE)
  else()
    find_path(MARIADB_INCLUDE_DIR NAMES mysql.h PATH_SUFFIXES mariadb mysql)
    find_library(MARIADB_LIBRARY NAMES mariadb libmariadb mariadbclient mysqlclient libmysql)
    if(MARIADB_INCLUDE_DIR AND MARIADB_LIBRARY)
      add_library(vscpdb_mariadb INTERFACE)
      target_include_directories(vscpdb_mariadb INTERFACE "${MARIADB_INCLUDE_DIR}")
      target_link_libraries(vscpdb_mariadb INTERFACE "${MARIADB_LIBRARY}")
      list(APPEND VSCPDB_LIBS vscpdb_mariadb)
      set(_mariadb_found TRUE)
    endif()
  endif()
  if(_mariadb_found)
    list(APPEND VSCPDB_DEFINES VSCPL2DRV_DB_WITH_MARIADB)
    list(APPEND VSCPDB_BACKEND_SOURCES ${CMAKE_SOURCE_DIR}/src/backends/mariadb.cpp)
    list(APPEND VSCPDB_BACKENDS_BUILT "MariaDB/MySQL")
  elseif(VSCPL2DRV_DB_MARIADB STREQUAL "ON")
    message(FATAL_ERROR "MariaDB/MySQL client library not found: install libmariadb-dev or set VSCPL2DRV_DB_MARIADB=OFF")
  endif()
endif()

# ---- MSSQL through ODBC ----
if(NOT VSCPL2DRV_DB_ODBC STREQUAL "OFF")
  find_package(ODBC QUIET)
  if(ODBC_FOUND)
    list(APPEND VSCPDB_LIBS ODBC::ODBC)
    list(APPEND VSCPDB_DEFINES VSCPL2DRV_DB_WITH_ODBC)
    list(APPEND VSCPDB_BACKEND_SOURCES ${CMAKE_SOURCE_DIR}/src/backends/odbc.cpp)
    list(APPEND VSCPDB_BACKENDS_BUILT "MSSQL (ODBC)")
  elseif(VSCPL2DRV_DB_ODBC STREQUAL "ON")
    message(FATAL_ERROR "ODBC not found: install unixodbc-dev or set VSCPL2DRV_DB_ODBC=OFF")
  endif()
endif()

if(NOT VSCPDB_BACKENDS_BUILT)
  message(FATAL_ERROR "No database support: turn on at least one of SQLite, PostgreSQL, MariaDB or ODBC")
endif()
string(REPLACE ";" ", " _built "${VSCPDB_BACKENDS_BUILT}")
message(STATUS "vscpl2drv-db databases: ${_built}")
