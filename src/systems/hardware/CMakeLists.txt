# HardwareSystem library (ws-sys-hardware) and HAL/profile unit tests.
# Task 1.1.2 provides device_profile.cpp and mock_driver.cpp; Task 1.1.3 adds
# hardware_worker.cpp, lease_lock.cpp, and hardware_system.cpp.

add_library(ws-sys-hardware STATIC
  "${CMAKE_SOURCE_DIR}/src/details/systems/hardware/device_profile.cpp"
  "${CMAKE_SOURCE_DIR}/src/details/systems/hardware/mock_driver.cpp"
)
add_library(ws::sys::hardware ALIAS ws-sys-hardware)

target_include_directories(ws-sys-hardware
  PRIVATE
    "${CMAKE_SOURCE_DIR}/src"
)

target_link_libraries(ws-sys-hardware
  PUBLIC
    scope_lab::system_headers
    ws::error
    ws::config
    ws::bus
  PRIVATE
    nlohmann_json::nlohmann_json
    Threads::Threads
)

scope_lab_apply_warnings(ws-sys-hardware)

if(BUILD_TESTING)
  add_executable(scope_lab_mock_driver_profile_test
    "${CMAKE_SOURCE_DIR}/tests/unit/hardware/mock_driver_profile_test.cpp"
  )
  target_include_directories(scope_lab_mock_driver_profile_test
    PRIVATE
      "${CMAKE_SOURCE_DIR}/src"
  )
  target_link_libraries(scope_lab_mock_driver_profile_test
    PRIVATE
      ws-sys-hardware
      nlohmann_json::nlohmann_json
      Catch2::Catch2WithMain
  )
  scope_lab_apply_warnings(scope_lab_mock_driver_profile_test)

  catch_discover_tests(scope_lab_mock_driver_profile_test
    DISCOVERY_MODE PRE_TEST
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    PROPERTIES
      TIMEOUT 30
  )
endif()
