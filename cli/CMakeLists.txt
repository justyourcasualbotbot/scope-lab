# scope-cli: thin client for the scoped API. It only depends on the wire
# contract, never on the daemon's systems.

add_library(scope_lab_cli STATIC
  "${CMAKE_CURRENT_SOURCE_DIR}/cli_client.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/cli_commands.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/cli_profile.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/cli_settings.cpp"
)
add_library(scope_lab::cli ALIAS scope_lab_cli)
target_include_directories(scope_lab_cli
  PUBLIC
    "${CMAKE_SOURCE_DIR}"
  PRIVATE
    "${CMAKE_SOURCE_DIR}/src"
    # request_source.h, the one public header the wire contract shares.
    "${CMAKE_SOURCE_DIR}/include/user"
)
target_compile_definitions(scope_lab_cli
  PRIVATE
    SCOPED_VERSION="${PROJECT_VERSION}"
)
target_link_libraries(scope_lab_cli
  PUBLIC
    nlohmann_json::nlohmann_json
  PRIVATE
    Boost::headers
    OpenSSL::SSL
    OpenSSL::Crypto
    Threads::Threads
)
scope_lab_apply_warnings(scope_lab_cli)

add_executable(scope-cli "${CMAKE_CURRENT_SOURCE_DIR}/main.cpp")
# build/<preset>/scope-cli, also reachable as "scope".
set_target_properties(scope-cli PROPERTIES
  RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}"
)
target_link_libraries(scope-cli PRIVATE scope_lab::cli)
scope_lab_apply_warnings(scope-cli)
add_custom_command(TARGET scope-cli POST_BUILD
  COMMAND "${CMAKE_COMMAND}" -E create_symlink scope-cli
          "${CMAKE_BINARY_DIR}/scope"
  VERBATIM
)

if(BUILD_TESTING)
  add_executable(scope_lab_cli_test
    "${CMAKE_SOURCE_DIR}/tests/unit/cli/cli_test.cpp"
  )
  target_link_libraries(scope_lab_cli_test
    PRIVATE
      scope_lab::cli
      Boost::headers
      Threads::Threads
      Catch2::Catch2WithMain
  )
  scope_lab_apply_warnings(scope_lab_cli_test)
  catch_discover_tests(scope_lab_cli_test
    DISCOVERY_MODE PRE_TEST
    PROPERTIES
      TIMEOUT 30
  )

  add_executable(scope_lab_daemon_cli_e2e_test
    "${CMAKE_SOURCE_DIR}/tests/integration/daemon_cli_e2e_test.cpp"
  )
  target_compile_definitions(scope_lab_daemon_cli_e2e_test
    PRIVATE
      SCOPED_BINARY="$<TARGET_FILE:scoped>"
      SCOPE_CLI_BINARY="$<TARGET_FILE:scope-cli>"
  )
  target_link_libraries(scope_lab_daemon_cli_e2e_test
    PRIVATE
      nlohmann_json::nlohmann_json
      OpenSSL::Crypto
      Threads::Threads
      Catch2::Catch2WithMain
  )
  target_include_directories(scope_lab_daemon_cli_e2e_test
    PRIVATE
      "${CMAKE_SOURCE_DIR}/tests"
  )
  add_dependencies(scope_lab_daemon_cli_e2e_test scoped scope-cli)
  scope_lab_apply_warnings(scope_lab_daemon_cli_e2e_test)
  catch_discover_tests(scope_lab_daemon_cli_e2e_test
    DISCOVERY_MODE PRE_TEST
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    PROPERTIES
      TIMEOUT 60
      LABELS "integration"
  )

  add_executable(scope_lab_settings_profiles_e2e_test
    "${CMAKE_SOURCE_DIR}/tests/integration/settings_profiles_e2e_test.cpp"
  )
  target_compile_definitions(scope_lab_settings_profiles_e2e_test
    PRIVATE
      SCOPED_BINARY="$<TARGET_FILE:scoped>"
      SCOPE_CLI_BINARY="$<TARGET_FILE:scope-cli>"
  )
  target_link_libraries(scope_lab_settings_profiles_e2e_test
    PRIVATE
      nlohmann_json::nlohmann_json
      Boost::headers
      Threads::Threads
      Catch2::Catch2WithMain
  )
  target_include_directories(scope_lab_settings_profiles_e2e_test
    PRIVATE
      "${CMAKE_SOURCE_DIR}/tests"
  )
  add_dependencies(scope_lab_settings_profiles_e2e_test scoped scope-cli)
  scope_lab_apply_warnings(scope_lab_settings_profiles_e2e_test)
  catch_discover_tests(scope_lab_settings_profiles_e2e_test
    DISCOVERY_MODE PRE_TEST
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    PROPERTIES
      TIMEOUT 60
      LABELS "integration"
  )

  add_test(NAME "install.sh keeps settings and captures"
    COMMAND "${CMAKE_SOURCE_DIR}/tests/integration/install_test.sh"
      "$<TARGET_FILE:scoped>"
  )
  set_tests_properties("install.sh keeps settings and captures" PROPERTIES
    TIMEOUT 60
    LABELS "integration"
  )
endif()
