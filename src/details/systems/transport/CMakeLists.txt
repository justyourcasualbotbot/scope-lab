# Transport core library (AuthMiddleware, binary SCPF WS codec, ApiDispatcher)
# and standalone unit tests (zero socket dependencies).

add_library(scope_lab_transport_core STATIC
  "${CMAKE_CURRENT_SOURCE_DIR}/auth_middleware.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/refused_request_log.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/binary_ws_codec.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/api_error_mapper.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/api_wire_parse.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/api_wire_json.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/api_dispatcher.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/api_dispatcher_captures.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/api_dispatcher_settings.cpp"
)
add_library(scope_lab::transport_core ALIAS scope_lab_transport_core)

target_include_directories(scope_lab_transport_core
  PUBLIC
    "${CMAKE_SOURCE_DIR}/src"
)

target_link_libraries(scope_lab_transport_core
  PUBLIC
    scope_lab::system_headers
    scope_lab::platform
    nlohmann_json::nlohmann_json
    OpenSSL::Crypto
    Threads::Threads
)

scope_lab_apply_warnings(scope_lab_transport_core)

if(BUILD_TESTING)
  add_executable(scope_lab_dispatcher_auth_codec_test
    "${CMAKE_SOURCE_DIR}/tests/unit/transport/dispatcher_auth_codec_test.cpp"
    "${CMAKE_SOURCE_DIR}/tests/unit/transport/error_field_path_test.cpp"
    "${CMAKE_SOURCE_DIR}/tests/unit/transport/refused_request_log_test.cpp"
  )
  target_include_directories(scope_lab_dispatcher_auth_codec_test
    PRIVATE
      "${CMAKE_SOURCE_DIR}/src"
  )
  target_link_libraries(scope_lab_dispatcher_auth_codec_test
    PRIVATE
      scope_lab::transport_core
      Catch2::Catch2WithMain
  )
  scope_lab_apply_warnings(scope_lab_dispatcher_auth_codec_test)

  catch_discover_tests(scope_lab_dispatcher_auth_codec_test
    DISCOVERY_MODE PRE_TEST
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    PROPERTIES
      TIMEOUT 30
  )
endif()
