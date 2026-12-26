# AnalysisSystem library (ws-sys-analysis) and unit tests.

add_library(ws-sys-analysis STATIC
  "${CMAKE_SOURCE_DIR}/src/details/systems/analysis/plugin_context.cpp"
  "${CMAKE_SOURCE_DIR}/src/details/systems/analysis/plugin_registry.cpp"
  "${CMAKE_SOURCE_DIR}/src/details/systems/analysis/used_channels.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/analysis_system.cpp"
)
add_library(ws::sys::analysis ALIAS ws-sys-analysis)

target_include_directories(ws-sys-analysis
  PRIVATE
    "${CMAKE_SOURCE_DIR}/src"
)

target_link_libraries(ws-sys-analysis
  PUBLIC
    scope_lab::system_headers
    ws::error
    ws::config
    ws::bus
  PRIVATE
    nlohmann_json::nlohmann_json
    Threads::Threads
)

scope_lab_apply_warnings(ws-sys-analysis)

if(BUILD_TESTING)
  add_executable(scope_lab_analysis_system_test
    "${CMAKE_SOURCE_DIR}/tests/unit/analysis/analysis_system_test.cpp"
  )
  target_include_directories(scope_lab_analysis_system_test
    PRIVATE
      "${CMAKE_SOURCE_DIR}/src"
  )
  target_link_libraries(scope_lab_analysis_system_test
    PRIVATE
      ws-sys-analysis
      nlohmann_json::nlohmann_json
      Catch2::Catch2WithMain
  )
  scope_lab_apply_warnings(scope_lab_analysis_system_test)

  catch_discover_tests(scope_lab_analysis_system_test
    DISCOVERY_MODE PRE_TEST
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    PROPERTIES
      TIMEOUT 30
  )

  add_executable(scope_lab_tier1_plugins_test
    "${CMAKE_SOURCE_DIR}/tests/unit/analysis/tier1_plugins_test.cpp"
  )
  target_include_directories(scope_lab_tier1_plugins_test
    PRIVATE
      "${CMAKE_SOURCE_DIR}/src"
  )
  target_link_libraries(scope_lab_tier1_plugins_test
    PRIVATE
      ws-sys-analysis
      ws::sys::acquisition
      nlohmann_json::nlohmann_json
      Catch2::Catch2WithMain
  )
  scope_lab_apply_warnings(scope_lab_tier1_plugins_test)

  catch_discover_tests(scope_lab_tier1_plugins_test
    DISCOVERY_MODE PRE_TEST
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    PROPERTIES
      TIMEOUT 30
  )
endif()
