# App layer: implements include/user/user_api.h on top of the five systems, plus
# the scoped executable. Consumers of app_api see exactly three include roots:
# include/user/, the generated user_types.h and ws::error.

add_library(scope_lab_app_api STATIC
  "${CMAKE_CURRENT_SOURCE_DIR}/app_api.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/app_options.cpp"
)
add_library(scope_lab::app_api ALIAS scope_lab_app_api)

target_include_directories(scope_lab_app_api
  PRIVATE
    "${CMAKE_SOURCE_DIR}/src"
)
target_compile_definitions(scope_lab_app_api
  PRIVATE
    SCOPED_VERSION="${PROJECT_VERSION}"
)
target_link_libraries(scope_lab_app_api
  PUBLIC
    scope_lab::user_headers
  PRIVATE
    scope_lab::system_headers
    scope_lab::platform
    ws::sys::config
    ws::sys::hardware
    ws::sys::acquisition
    ws::sys::analysis
    ws::sys::transport
    nlohmann_json::nlohmann_json
    Threads::Threads
)
scope_lab_apply_warnings(scope_lab_app_api)

add_executable(scoped "${CMAKE_SOURCE_DIR}/app/main.cpp")
# build/<preset>/scoped
set_target_properties(scoped PROPERTIES
  RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}"
)
target_link_libraries(scoped PRIVATE scope_lab::app_api)
scope_lab_apply_warnings(scoped)

if(BUILD_TESTING)
  # Links only app_api, so it also proves the include isolation of app/main.cpp.
  add_executable(scope_lab_app_api_test
    "${CMAKE_SOURCE_DIR}/tests/integration/app_api_test.cpp"
  )
  target_compile_definitions(scope_lab_app_api_test
    PRIVATE
      SCOPED_BINARY="$<TARGET_FILE:scoped>"
  )
  target_include_directories(scope_lab_app_api_test
    PRIVATE
      "${CMAKE_SOURCE_DIR}/tests"
  )
  target_link_libraries(scope_lab_app_api_test
    PRIVATE
      scope_lab::app_api
      nlohmann_json::nlohmann_json
      Threads::Threads
      Catch2::Catch2WithMain
  )
  add_dependencies(scope_lab_app_api_test scoped)
  scope_lab_apply_warnings(scope_lab_app_api_test)

  catch_discover_tests(scope_lab_app_api_test
    DISCOVERY_MODE PRE_TEST
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    PROPERTIES
      TIMEOUT 60
      LABELS "integration"
  )
endif()
