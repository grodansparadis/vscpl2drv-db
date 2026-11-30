# Tests for vscpl2drv-db (-DVSCPL2DRV_DB_BUILD_TESTS=ON, then ctest)

# Without a database
add_executable(test_core test_core.cpp)
target_link_libraries(test_core PRIVATE vscpdb_core)
add_test(NAME core COMMAND test_core)

add_executable(test_spool test_spool.cpp)
target_link_libraries(test_spool PRIVATE vscpdb_core)
add_test(NAME spool COMMAND test_spool)

# The built driver through its API, with SQLite
if(VSCPL2DRV_DB_SQLITE)
  add_executable(test_driver test_driver.cpp)
  target_link_libraries(test_driver PRIVATE vscpdb_core)
  add_dependencies(test_driver vscpl2drv-db)
  add_test(NAME driver COMMAND test_driver $<TARGET_FILE:vscpl2drv-db>)
  set_tests_properties(driver PROPERTIES TIMEOUT 300)
endif()

# Against database servers given in VSCPDB_TEST_POSTGRESQL, VSCPDB_TEST_MARIADB,
# VSCPDB_TEST_MSSQL (JSON of a "database" section); SQLite when none is given
add_executable(test_backends test_backends.cpp)
target_link_libraries(test_backends PRIVATE vscpdb_core)
add_test(NAME backends COMMAND test_backends)
set_tests_properties(backends PROPERTIES TIMEOUT 600)
