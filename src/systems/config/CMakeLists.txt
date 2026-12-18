# ConfigSystem library (ws-sys-config) and unit tests.

add_library(ws-sys-config STATIC
  config_system.cpp
)
add_library(ws::sys::config ALIAS ws-sys-config)

target_include_directories(ws-sys-config
  PRIVATE
    "${CMAKE_SOURCE_DIR}/src"
)

target_link_libraries(ws-sys-config
  PUBLIC
    scope_lab::system_headers
    ws::error
    ws::config
    ws::bus
  PRIVATE
    nlohmann_json::nlohmann_json
    Threads::Threads
)

scope_lab_apply_warnings(ws-sys-config)

if(BUILD_TESTING)
  add_executable(scope_lab_config_system_test
    "${CMAKE_SOURCE_DIR}/tests/unit/config/config_system_test.cpp"
  )
  target_include_directories(scope_lab_config_system_test
    PRIVATE
      "${CMAKE_SOURCE_DIR}/src"
  )
  target_link_libraries(scope_lab_config_system_test
    PRIVATE
      ws-sys-config
      nlohmann_json::nlohmann_json
      Catch2::Catch2WithMain
  )
  scope_lab_apply_warnings(scope_lab_config_system_test)

  catch_discover_tests(scope_lab_config_system_test
    DISCOVERY_MODE PRE_TEST
    PROPERTIES
      TIMEOUT 30
  )
endif()
