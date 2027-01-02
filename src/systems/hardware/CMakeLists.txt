# HardwareSystem library (ws-sys-hardware) and HAL/profile/system unit tests.

add_library(ws-sys-hardware STATIC
  "${CMAKE_SOURCE_DIR}/src/details/systems/hardware/device_profile.cpp"
  "${CMAKE_SOURCE_DIR}/src/details/systems/hardware/mock_capabilities.cpp"
  "${CMAKE_SOURCE_DIR}/src/details/systems/hardware/mock_driver.cpp"
  "${CMAKE_SOURCE_DIR}/src/details/systems/hardware/mock_motion.cpp"
  "${CMAKE_SOURCE_DIR}/src/details/systems/hardware/mock_trigger.cpp"
  "${CMAKE_SOURCE_DIR}/src/details/systems/hardware/lease_lock.cpp"
  "${CMAKE_SOURCE_DIR}/src/details/systems/hardware/hardware_worker.cpp"
  "${CMAKE_SOURCE_DIR}/src/systems/hardware/hardware_system.cpp"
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

  add_executable(scope_lab_mock_trigger_test
    "${CMAKE_SOURCE_DIR}/tests/unit/hardware/mock_trigger_test.cpp"
  )
  target_include_directories(scope_lab_mock_trigger_test
    PRIVATE
      "${CMAKE_SOURCE_DIR}/src"
  )
  target_link_libraries(scope_lab_mock_trigger_test
    PRIVATE
      ws-sys-hardware
      Catch2::Catch2WithMain
  )
  scope_lab_apply_warnings(scope_lab_mock_trigger_test)

  catch_discover_tests(scope_lab_mock_trigger_test
    DISCOVERY_MODE PRE_TEST
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    PROPERTIES
      TIMEOUT 30
  )

  add_executable(scope_lab_hardware_system_test
    "${CMAKE_SOURCE_DIR}/tests/unit/hardware/hardware_system_test.cpp"
  )
  target_include_directories(scope_lab_hardware_system_test
    PRIVATE
      "${CMAKE_SOURCE_DIR}/src"
  )
  target_link_libraries(scope_lab_hardware_system_test
    PRIVATE
      ws-sys-hardware
      nlohmann_json::nlohmann_json
      Catch2::Catch2WithMain
  )
  scope_lab_apply_warnings(scope_lab_hardware_system_test)

  catch_discover_tests(scope_lab_hardware_system_test
    DISCOVERY_MODE PRE_TEST
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    PROPERTIES
      TIMEOUT 30
  )

  add_executable(scope_lab_hardware_preview_config_test
    "${CMAKE_SOURCE_DIR}/tests/unit/hardware/capture_abort_test.cpp"
    "${CMAKE_SOURCE_DIR}/tests/unit/hardware/config_field_path_test.cpp"
    "${CMAKE_SOURCE_DIR}/tests/unit/hardware/preview_stream_test.cpp"
  )
  target_include_directories(scope_lab_hardware_preview_config_test
    PRIVATE
      "${CMAKE_SOURCE_DIR}/src"
  )
  target_link_libraries(scope_lab_hardware_preview_config_test
    PRIVATE
      ws-sys-hardware
      Catch2::Catch2WithMain
  )
  scope_lab_apply_warnings(scope_lab_hardware_preview_config_test)

  catch_discover_tests(scope_lab_hardware_preview_config_test
    DISCOVERY_MODE PRE_TEST
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    PROPERTIES
      TIMEOUT 30
  )
endif()
