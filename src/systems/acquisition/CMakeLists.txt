# AcquisitionSystem library (ws-sys-acquisition) and unit tests.

add_library(ws-sys-acquisition STATIC
  "${CMAKE_SOURCE_DIR}/src/details/systems/acquisition/slab_pool.cpp"
  "${CMAKE_SOURCE_DIR}/src/details/systems/acquisition/logic_source.cpp"
  "${CMAKE_SOURCE_DIR}/src/details/systems/acquisition/analog_decimator.cpp"
  "${CMAKE_SOURCE_DIR}/src/details/systems/acquisition/digital_compressor.cpp"
  "${CMAKE_SOURCE_DIR}/src/details/systems/acquisition/capture_store.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/acquisition_system.cpp"
)
add_library(ws::sys::acquisition ALIAS ws-sys-acquisition)

target_include_directories(ws-sys-acquisition
  PRIVATE
    "${CMAKE_SOURCE_DIR}/src"
)

target_link_libraries(ws-sys-acquisition
  PUBLIC
    scope_lab::system_headers
    ws::error
    ws::config
    ws::bus
  PRIVATE
    nlohmann_json::nlohmann_json
    Threads::Threads
)

scope_lab_apply_warnings(ws-sys-acquisition)

if(BUILD_TESTING)
  add_executable(scope_lab_slab_pool_logic_test
    "${CMAKE_SOURCE_DIR}/tests/unit/acquisition/slab_pool_logic_test.cpp"
  )
  target_include_directories(scope_lab_slab_pool_logic_test
    PRIVATE
      "${CMAKE_SOURCE_DIR}/src"
  )
  target_link_libraries(scope_lab_slab_pool_logic_test
    PRIVATE
      ws-sys-acquisition
      Catch2::Catch2WithMain
  )
  scope_lab_apply_warnings(scope_lab_slab_pool_logic_test)

  catch_discover_tests(scope_lab_slab_pool_logic_test
    DISCOVERY_MODE PRE_TEST
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    PROPERTIES
      TIMEOUT 30
  )

  add_executable(scope_lab_decimator_compressor_test
    "${CMAKE_SOURCE_DIR}/tests/unit/acquisition/decimator_compressor_test.cpp"
  )
  target_include_directories(scope_lab_decimator_compressor_test
    PRIVATE
      "${CMAKE_SOURCE_DIR}/src"
  )
  target_link_libraries(scope_lab_decimator_compressor_test
    PRIVATE
      ws-sys-acquisition
      Catch2::Catch2WithMain
  )
  scope_lab_apply_warnings(scope_lab_decimator_compressor_test)

  catch_discover_tests(scope_lab_decimator_compressor_test
    DISCOVERY_MODE PRE_TEST
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    PROPERTIES
      TIMEOUT 30
  )

  add_executable(scope_lab_capture_store_test
    "${CMAKE_SOURCE_DIR}/tests/unit/acquisition/capture_store_test.cpp"
  )
  target_include_directories(scope_lab_capture_store_test
    PRIVATE
      "${CMAKE_SOURCE_DIR}/src"
  )
  target_link_libraries(scope_lab_capture_store_test
    PRIVATE
      ws-sys-acquisition
      nlohmann_json::nlohmann_json
      Catch2::Catch2WithMain
  )
  scope_lab_apply_warnings(scope_lab_capture_store_test)

  catch_discover_tests(scope_lab_capture_store_test
    DISCOVERY_MODE PRE_TEST
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    PROPERTIES
      TIMEOUT 30
  )

  add_executable(scope_lab_acquisition_system_test
    "${CMAKE_SOURCE_DIR}/tests/unit/acquisition/acquisition_system_test.cpp"
  )
  target_include_directories(scope_lab_acquisition_system_test
    PRIVATE
      "${CMAKE_SOURCE_DIR}/src"
  )
  target_link_libraries(scope_lab_acquisition_system_test
    PRIVATE
      ws-sys-acquisition
      nlohmann_json::nlohmann_json
      Catch2::Catch2WithMain
  )
  scope_lab_apply_warnings(scope_lab_acquisition_system_test)

  catch_discover_tests(scope_lab_acquisition_system_test
    DISCOVERY_MODE PRE_TEST
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    PROPERTIES
      TIMEOUT 30
  )
endif()
