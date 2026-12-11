# Resolves workspace base libraries (from deps.json via $WS_ROOT/ws-libs/),
# system packages (Boost, OpenSSL, nlohmann_json, Catch2), and optional PicoSDK.

set(SCOPED_WS_ROOT "" CACHE PATH "Override path to shared workspace root containing ws-libs/")
set(SCOPED_PICOSDK_ROOT "" CACHE PATH "Override search root for host-native PicoSDK")

set(_deps_manifest "${CMAKE_SOURCE_DIR}/deps.json")
if(NOT EXISTS "${_deps_manifest}")
  message(FATAL_ERROR "Missing dependency manifest: ${_deps_manifest}")
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_deps_manifest}")

file(READ "${_deps_manifest}" _deps_json)

# Resolve WS_ROOT: explicit cache override -> ENV{WS_ROOT} -> ENV{HOME}/ws
if(SCOPED_WS_ROOT)
  set(_resolved_ws_root "${SCOPED_WS_ROOT}")
elseif(DEFINED ENV{WS_ROOT} AND NOT "$ENV{WS_ROOT}" STREQUAL "")
  set(_resolved_ws_root "$ENV{WS_ROOT}")
elseif(DEFINED ENV{HOME} AND NOT "$ENV{HOME}" STREQUAL "")
  set(_resolved_ws_root "$ENV{HOME}/ws")
else()
  message(FATAL_ERROR
    "Could not resolve WS_ROOT. Set WS_ROOT environment variable or pass -DSCOPED_WS_ROOT=<path>.")
endif()

# 1. System packages
if(POLICY CMP0167)
  cmake_policy(SET CMP0167 NEW)
endif()
find_package(Threads REQUIRED)
find_package(nlohmann_json CONFIG REQUIRED)
find_package(Boost CONFIG REQUIRED)
find_package(OpenSSL REQUIRED)

if(NOT TARGET Boost::headers AND TARGET Boost::boost)
  add_library(Boost::headers ALIAS Boost::boost)
endif()

if(BUILD_TESTING)
  find_package(Catch2 3 CONFIG REQUIRED)
  include(Catch)
endif()

# 2. Workspace base libraries (linked from $WS_ROOT/ws-libs/, never vendored)
# Disable standalone tests on base libraries so they do not duplicate into scope-lab's CTest suite.
set(WS_ERROR_BUILD_TESTS OFF CACHE BOOL "Disable ws-error-cpp23 standalone tests" FORCE)
set(WS_CONFIG_BUILD_TESTS OFF CACHE BOOL "Disable ws-config-cpp23 standalone tests" FORCE)
set(WS_BUS_BUILD_TESTS OFF CACHE BOOL "Disable ws-bus-cpp23 standalone tests" FORCE)

set(_cpp_ws_libs "ws-error-cpp23" "ws-config-cpp23" "ws-bus-cpp23")
foreach(_lib_name IN LISTS _cpp_ws_libs)
  string(JSON _lib_subpath GET "${_deps_json}" "ws_libs" "${_lib_name}" "subpath")
  string(JSON _lib_version GET "${_deps_json}" "ws_libs" "${_lib_name}" "version")
  string(JSON _lib_target GET "${_deps_json}" "ws_libs" "${_lib_name}" "cmake_target")
  string(JSON _lib_alias GET "${_deps_json}" "ws_libs" "${_lib_name}" "cmake_alias")

  set(_lib_dir "${_resolved_ws_root}/${_lib_subpath}")
  if(NOT EXISTS "${_lib_dir}/CMakeLists.txt")
    message(FATAL_ERROR
      "Required ws-base-lib '${_lib_name}' (${_lib_version}) not found at '${_lib_dir}'. "
      "Check WS_ROOT ('${_resolved_ws_root}') and deps.json.")
  endif()

  if(NOT TARGET "${_lib_target}")
    # Pass SYSTEM so headers from base libraries never fail project -Wpedantic/-Werror.
    add_subdirectory(
      "${_lib_dir}"
      "${CMAKE_BINARY_DIR}/_deps/${_lib_name}"
      EXCLUDE_FROM_ALL
      SYSTEM
    )
  endif()

  if(NOT TARGET "${_lib_target}" OR NOT TARGET "${_lib_alias}")
    message(FATAL_ERROR
      "ws-base-lib '${_lib_name}' did not define expected targets '${_lib_target}' and '${_lib_alias}'.")
  endif()

  message(STATUS "scope-lab: linked ${_lib_name} (${_lib_version}) -> ${_lib_alias}")
endforeach()

# 3. Optional host-native PicoSDK (enabled only when SCOPED_DRIVER_PICO=ON)
if(SCOPED_DRIVER_PICO)
  set(_pico_search_paths "")
  if(SCOPED_PICOSDK_ROOT)
    list(APPEND _pico_search_paths "${SCOPED_PICOSDK_ROOT}")
  endif()

  string(JSON _pico_path_count LENGTH "${_deps_json}" "optional_sdks" "picosdk" "search_paths")
  math(EXPR _pico_last_idx "${_pico_path_count} - 1")
  foreach(_idx RANGE 0 ${_pico_last_idx})
    string(JSON _p GET "${_deps_json}" "optional_sdks" "picosdk" "search_paths" ${_idx})
    list(APPEND _pico_search_paths "${_p}")
  endforeach()

  string(JSON _pico_inc_sub GET "${_deps_json}" "optional_sdks" "picosdk" "include_subpath")
  string(JSON _pico_lib_sub GET "${_deps_json}" "optional_sdks" "picosdk" "lib_subpath")
  string(JSON _pico_lib_name GET "${_deps_json}" "optional_sdks" "picosdk" "library_name")

  find_path(PICOSDK_INCLUDE_DIR
    NAMES libps5000a/ps5000aApi.h ps5000aApi.h
    PATHS ${_pico_search_paths}
    PATH_SUFFIXES "${_pico_inc_sub}"
  )
  find_library(PICOSDK_LIBRARY
    NAMES "${_pico_lib_name}"
    PATHS ${_pico_search_paths}
    PATH_SUFFIXES "${_pico_lib_sub}"
  )

  if(NOT PICOSDK_INCLUDE_DIR OR NOT PICOSDK_LIBRARY)
    message(FATAL_ERROR
      "SCOPED_DRIVER_PICO=ON requires host-native PicoSDK (${_pico_lib_name}), "
      "but it was not found under: ${_pico_search_paths}. "
      "Run pico-release on a host with /opt/picoscope installed or set -DSCOPED_PICOSDK_ROOT=<path>.")
  endif()

  add_library(scope_lab_picosdk INTERFACE)
  add_library(scope_lab::picosdk ALIAS scope_lab_picosdk)
  target_include_directories(scope_lab_picosdk SYSTEM INTERFACE "${PICOSDK_INCLUDE_DIR}")
  target_link_libraries(scope_lab_picosdk INTERFACE "${PICOSDK_LIBRARY}")
  target_compile_definitions(scope_lab_picosdk INTERFACE SCOPED_DRIVER_PICO_ENABLED=1)
  message(STATUS "scope-lab: found PicoSDK at ${PICOSDK_INCLUDE_DIR} (${PICOSDK_LIBRARY})")
endif()
