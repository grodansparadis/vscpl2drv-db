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
