# Portable OS shim library (scope_lab_platform) and unit tests.

add_library(scope_lab_platform STATIC
  "${CMAKE_CURRENT_SOURCE_DIR}/linux/platform_linux.cpp"
)
add_library(scope_lab::platform ALIAS scope_lab_platform)

target_include_directories(scope_lab_platform
  PRIVATE
    "${CMAKE_SOURCE_DIR}/src"
)

target_link_libraries(scope_lab_platform
  PRIVATE
    Threads::Threads
)

scope_lab_apply_warnings(scope_lab_platform)

if(BUILD_TESTING)
  add_executable(scope_lab_platform_test
    "${CMAKE_SOURCE_DIR}/tests/unit/transport/platform_test.cpp"
  )
  target_include_directories(scope_lab_platform_test
    PRIVATE
      "${CMAKE_SOURCE_DIR}/src"
  )
  target_link_libraries(scope_lab_platform_test
    PRIVATE
      scope_lab_platform
      scope_lab::system_headers
      nlohmann_json::nlohmann_json
      Threads::Threads
      Catch2::Catch2WithMain
  )
  scope_lab_apply_warnings(scope_lab_platform_test)

  catch_discover_tests(scope_lab_platform_test
    DISCOVERY_MODE PRE_TEST
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    PROPERTIES
      TIMEOUT 30
  )
endif()
