cmake_minimum_required(VERSION 3.28)

project(scope_lab
  VERSION 0.1.0
  DESCRIPTION "Offline-buildable C++23 PicoScope MSO oscilloscope daemon and web UI"
  LANGUAGES CXX
)

# Project-wide C++23 baseline
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)

# Feature and tooling toggles
option(SCOPED_DRIVER_PICO "Enable host-native PicoSDK 5000A hardware driver" OFF)
option(SCOPED_ENABLE_PLUGINS "Enable optional DSP and protocol plugins (OFF in minimal preset)" ON)
option(SCOPED_ENABLE_CLANG_TIDY "Run clang-tidy on scope-lab project targets" OFF)

include(CTest)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
include(warnings)
include(Dependencies)
include(generate_user_types)
include(generate_plugin_registry)

# Declare optional MVP plugin feature toggles (all OFF in minimal preset)
set(SCOPED_DECLARED_PLUGINS "")
set(SCOPED_ENABLED_PLUGINS "")
# Tier 1 plugins (Phase 1)
scope_lab_declare_plugin(BASIC_VOLTAGE ON "Enable basic voltage measurements plugin")
scope_lab_declare_plugin(TIMING_EDGES ON "Enable timing and edge interval measurements plugin")
scope_lab_declare_plugin(GPIO_EVENTS ON "Enable 16-channel GPIO event detection plugin")
# Tier 1.5 plugins (Phase 5)
scope_lab_declare_plugin(DIFF_CHANNEL ON "Enable differential math channel plugin")
scope_lab_declare_plugin(DECODE_UART ON "Enable UART protocol decoder plugin")
scope_lab_declare_plugin(DECODE_SPI ON "Enable SPI protocol decoder plugin")
scope_lab_declare_plugin(DECODE_CAN ON "Enable CAN protocol decoder plugin")

# Enforce two distinct include roots:
#   1. scope_lab::user_headers   -> include/user/ + generated user_types.h (NO include/system/)
#   2. scope_lab::system_headers -> include/system/ + generated plugin_registry.h + user_headers
add_library(scope_lab_user_headers INTERFACE)
add_library(scope_lab::user_headers ALIAS scope_lab_user_headers)
target_compile_features(scope_lab_user_headers INTERFACE cxx_std_23)
target_include_directories(scope_lab_user_headers
  INTERFACE
    "${CMAKE_CURRENT_SOURCE_DIR}/include/user"
    "${CMAKE_BINARY_DIR}/generated/include/user"
)
target_link_libraries(scope_lab_user_headers
  INTERFACE
    ws::error
)

add_library(scope_lab_system_headers INTERFACE)
add_library(scope_lab::system_headers ALIAS scope_lab_system_headers)
target_compile_features(scope_lab_system_headers INTERFACE cxx_std_23)
target_include_directories(scope_lab_system_headers
  INTERFACE
    "${CMAKE_CURRENT_SOURCE_DIR}/include/system"
    "${CMAKE_BINARY_DIR}/generated/include/system"
)
target_link_libraries(scope_lab_system_headers
  INTERFACE
    scope_lab::user_headers
    ws::error
    ws::config
    ws::bus
)

# System shared-type headers (relative to include/system/) concatenated verbatim into
# build/<preset>/generated/include/user/user_types.h with named include guards preserved.
set(SCOPED_USER_TYPE_HEADERS
  systems/hardware/hardware_types.h
  systems/acquisition/acquisition_types.h
  systems/analysis/analysis_types.h
  systems/transport/transport_types.h
)

scope_lab_generate_user_types()
scope_lab_generate_plugin_registry()

add_subdirectory(src/details/platform)
add_subdirectory(src/details/systems/transport)
add_subdirectory(src/systems/config)
add_subdirectory(src/systems/hardware)
add_subdirectory(src/systems/acquisition)
add_subdirectory(src/systems/analysis)
add_subdirectory(src/systems/transport)
add_subdirectory(src/plugins)
add_subdirectory(src/app)
add_subdirectory(cli)

if(BUILD_TESTING)
  add_executable(scope_lab_smoke_test
    tests/unit/smoke_test.cpp
  )
  target_link_libraries(scope_lab_smoke_test
    PRIVATE
      scope_lab::system_headers
      ws::error
      ws::config
      ws::bus
      Catch2::Catch2WithMain
  )
  scope_lab_apply_warnings(scope_lab_smoke_test)

  catch_discover_tests(scope_lab_smoke_test
    DISCOVERY_MODE PRE_TEST
    PROPERTIES
      TIMEOUT 10
  )

  # Compile-time isolation guardrail: string_helpers.h and json_helpers.h must
  # never pull in ws::config (or ws::bus / ws::error / scope_lab::system_headers).
  add_executable(scope_lab_common_no_config_test
    tests/unit/common/common_no_config_test.cpp
  )
  target_include_directories(scope_lab_common_no_config_test
    PRIVATE
      "${CMAKE_SOURCE_DIR}/src"
  )
  target_link_libraries(scope_lab_common_no_config_test
    PRIVATE
      nlohmann_json::nlohmann_json
      Catch2::Catch2WithMain
  )
  scope_lab_apply_warnings(scope_lab_common_no_config_test)

  catch_discover_tests(scope_lab_common_no_config_test
    DISCOVERY_MODE PRE_TEST
    PROPERTIES
      TIMEOUT 30
  )

  add_executable(scope_lab_common_helpers_test
    tests/unit/common/common_helpers_test.cpp
  )
  target_include_directories(scope_lab_common_helpers_test
    PRIVATE
      "${CMAKE_SOURCE_DIR}/src"
  )
  target_link_libraries(scope_lab_common_helpers_test
    PRIVATE
      scope_lab::system_headers
      ws::config
      nlohmann_json::nlohmann_json
      Catch2::Catch2WithMain
  )
  scope_lab_apply_warnings(scope_lab_common_helpers_test)

  catch_discover_tests(scope_lab_common_helpers_test
    DISCOVERY_MODE PRE_TEST
    PROPERTIES
      TIMEOUT 30
  )

  add_executable(scope_lab_stage_1_1_integration_test
    tests/integration/stage_1_1_config_hardware_test.cpp
  )
  target_include_directories(scope_lab_stage_1_1_integration_test
    PRIVATE
      "${CMAKE_SOURCE_DIR}/src"
  )
  target_link_libraries(scope_lab_stage_1_1_integration_test
    PRIVATE
      ws::sys::config
      ws::sys::hardware
      nlohmann_json::nlohmann_json
      Catch2::Catch2WithMain
  )
  scope_lab_apply_warnings(scope_lab_stage_1_1_integration_test)

  catch_discover_tests(scope_lab_stage_1_1_integration_test
    DISCOVERY_MODE PRE_TEST
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    PROPERTIES
      LABELS "integration"
      TIMEOUT 30
  )

  add_executable(scope_lab_stage_1_2_integration_test
    tests/integration/stage_1_2_hardware_acquisition_test.cpp
  )
  target_include_directories(scope_lab_stage_1_2_integration_test
    PRIVATE
      "${CMAKE_SOURCE_DIR}/src"
  )
  target_link_libraries(scope_lab_stage_1_2_integration_test
    PRIVATE
      ws::sys::config
      ws::sys::hardware
      ws::sys::acquisition
      nlohmann_json::nlohmann_json
      Catch2::Catch2WithMain
  )
  scope_lab_apply_warnings(scope_lab_stage_1_2_integration_test)

  catch_discover_tests(scope_lab_stage_1_2_integration_test
    DISCOVERY_MODE PRE_TEST
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    PROPERTIES
      LABELS "integration"
      TIMEOUT 30
  )

  add_executable(scope_lab_preview_wait_test
    tests/integration/preview_wait_test.cpp
  )
  target_include_directories(scope_lab_preview_wait_test
    PRIVATE
      "${CMAKE_SOURCE_DIR}/src"
  )
  target_link_libraries(scope_lab_preview_wait_test
    PRIVATE
      ws::sys::hardware
      ws::sys::acquisition
      Catch2::Catch2WithMain
  )
  scope_lab_apply_warnings(scope_lab_preview_wait_test)

  catch_discover_tests(scope_lab_preview_wait_test
    DISCOVERY_MODE PRE_TEST
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    PROPERTIES
      LABELS "integration"
      TIMEOUT 30
  )

  add_executable(scope_lab_stage_1_3_integration_test
    tests/integration/stage_1_3_phase1_pipeline_test.cpp
  )
  target_include_directories(scope_lab_stage_1_3_integration_test
    PRIVATE
      "${CMAKE_SOURCE_DIR}/src"
  )
  target_link_libraries(scope_lab_stage_1_3_integration_test
    PRIVATE
      ws::sys::config
      ws::sys::hardware
      ws::sys::acquisition
      ws::sys::analysis
      nlohmann_json::nlohmann_json
      Catch2::Catch2WithMain
  )
  scope_lab_apply_warnings(scope_lab_stage_1_3_integration_test)

  catch_discover_tests(scope_lab_stage_1_3_integration_test
    DISCOVERY_MODE PRE_TEST
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    PROPERTIES
      LABELS "integration"
      TIMEOUT 30
  )
endif()

add_executable(acquisition_bench
  tests/bench/acquisition_bench.cpp
)
target_include_directories(acquisition_bench
  PRIVATE
    "${CMAKE_SOURCE_DIR}/src"
)
target_link_libraries(acquisition_bench
  PRIVATE
    ws::sys::acquisition
)
set_target_properties(acquisition_bench
  PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bench"
)
scope_lab_apply_warnings(acquisition_bench)

add_executable(ws_encode_bench
  tests/bench/ws_encode_bench.cpp
)
target_include_directories(ws_encode_bench
  PRIVATE
    "${CMAKE_SOURCE_DIR}/src"
)
target_link_libraries(ws_encode_bench
  PRIVATE
    scope_lab::transport_core
)
set_target_properties(ws_encode_bench
  PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bench"
)
scope_lab_apply_warnings(ws_encode_bench)
