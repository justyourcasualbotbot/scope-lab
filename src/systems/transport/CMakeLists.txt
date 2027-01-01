# TransportSystem library (ws-sys-transport) implementing Boost.Beast
# HTTP/HTTPS/WS (BeastServer), 0660 UDS (UdsServer), WS event bridge, and
# ws::Bus lifecycle wiring.

add_library(ws-sys-transport STATIC
  "${CMAKE_SOURCE_DIR}/src/details/systems/transport/dispatch_worker_pool.cpp"
  "${CMAKE_SOURCE_DIR}/src/details/systems/transport/static_asset_handler.cpp"
  "${CMAKE_SOURCE_DIR}/src/details/systems/transport/transport_config_schema.cpp"
  "${CMAKE_SOURCE_DIR}/src/details/systems/transport/ws_event_bridge.cpp"
  "${CMAKE_SOURCE_DIR}/src/details/systems/transport/ws_session.cpp"
  "${CMAKE_SOURCE_DIR}/src/details/systems/transport/beast_server.cpp"
  "${CMAKE_SOURCE_DIR}/src/details/systems/transport/uds_server.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/transport_system.cpp"
)
add_library(ws::sys::transport ALIAS ws-sys-transport)

target_include_directories(ws-sys-transport
  PRIVATE
    "${CMAKE_SOURCE_DIR}/src"
)

target_link_libraries(ws-sys-transport
  PUBLIC
    scope_lab::system_headers
    ws::error
    ws::config
    ws::bus
  PRIVATE
    scope_lab::transport_core
    scope_lab::platform
    Boost::headers
    OpenSSL::SSL
    OpenSSL::Crypto
    Threads::Threads
)

scope_lab_apply_warnings(ws-sys-transport)

if(BUILD_TESTING)
  foreach(suite IN ITEMS security_fuzz resilience uploads connections
                         refusals)
    add_executable(scope_lab_transport_${suite}_test
      "${CMAKE_SOURCE_DIR}/tests/security/transport_${suite}_test.cpp"
    )
    target_include_directories(scope_lab_transport_${suite}_test
      PRIVATE
        "${CMAKE_SOURCE_DIR}/src"
        "${CMAKE_SOURCE_DIR}/tests"
    )
    target_link_libraries(scope_lab_transport_${suite}_test
      PRIVATE
        ws::sys::transport
        ws::sys::config
        ws::sys::hardware
        ws::sys::acquisition
        ws::sys::analysis
        scope_lab::transport_core
        scope_lab::platform
        Boost::headers
        OpenSSL::SSL
        OpenSSL::Crypto
        nlohmann_json::nlohmann_json
        Threads::Threads
        Catch2::Catch2WithMain
    )
    scope_lab_apply_warnings(scope_lab_transport_${suite}_test)

    catch_discover_tests(scope_lab_transport_${suite}_test
      DISCOVERY_MODE PRE_TEST
      WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
      PROPERTIES
        LABELS "security"
        TIMEOUT 60
    )
  endforeach()

  add_executable(scope_lab_ws_preview_flow_test
    "${CMAKE_SOURCE_DIR}/tests/unit/transport/ws_preview_flow_test.cpp"
  )
  target_include_directories(scope_lab_ws_preview_flow_test
    PRIVATE
      "${CMAKE_SOURCE_DIR}/src"
      "${CMAKE_SOURCE_DIR}/tests"
  )
  target_link_libraries(scope_lab_ws_preview_flow_test
    PRIVATE
      ws::sys::transport
      scope_lab::transport_core
      Boost::headers
      OpenSSL::SSL
      OpenSSL::Crypto
      Threads::Threads
      Catch2::Catch2WithMain
  )
  scope_lab_apply_warnings(scope_lab_ws_preview_flow_test)

  catch_discover_tests(scope_lab_ws_preview_flow_test
    DISCOVERY_MODE PRE_TEST
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    PROPERTIES
      TIMEOUT 30
  )
endif()
