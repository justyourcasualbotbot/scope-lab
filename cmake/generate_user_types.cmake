# Generates build/<preset>/generated/include/user/user_types.h from the
# SCOPED_USER_TYPE_HEADERS list variable (entries relative to include/system/,
# e.g., systems/hardware/hardware_types.h), enforcing cpp23_tech_spec.md §8.5:
#   1. Plain .h extension (no .hpp/.hh/.hxx)
#   2. Named include guards (#ifndef <GUARD> / #define <GUARD> / #endif), no #pragma once
#   3. Self-containment (no includes of other systems/, system-only headers, or
#      non-ws/error/* base-library headers such as ws/config/* or ws/bus/*)
#   4. Verbatim concatenation preserving each header's named include guards so
#      app/main.cpp sees system types without include/system/ on its path and
#      src/app/app_api.cpp coexists with <systems/<name>/<name>_types.h> with
#      zero redefinitions.
#   5. Compile-time self-containment & include-root isolation against ONLY
#      scope_lab::user_headers (ZERO include/system/ on the include path).

function(_scope_lab_verify_header_guard abs_path rel_display)
  if(NOT abs_path MATCHES "\\.h$")
    message(FATAL_ERROR
      "scope-lab header policy violation: '${rel_display}' must use plain '.h' extension.")
  endif()

  file(READ "${abs_path}" _content)

  if(_content MATCHES "(^|\n)[ \t]*#[ \t]*pragma[ \t]+once")
    message(FATAL_ERROR
      "scope-lab header policy violation: '${rel_display}' uses '#pragma once'; "
      "named include guards (#ifndef/#define/#endif) are required.")
  endif()

  string(REGEX MATCH
    "(^|\n)[ \t]*#[ \t]*ifndef[ \t]+([A-Za-z_][A-Za-z0-9_]*)[ \t]*\r?\n[ \t]*#[ \t]*define[ \t]+([A-Za-z_][A-Za-z0-9_]*)"
    _guard_match
    "${_content}"
  )

  if(NOT _guard_match)
    message(FATAL_ERROR
      "scope-lab header policy violation: '${rel_display}' is missing a named include guard "
      "(#ifndef <GUARD> immediately followed by #define <GUARD>).")
  endif()

  set(_ifndef_sym "${CMAKE_MATCH_2}")
  set(_define_sym "${CMAKE_MATCH_3}")
  if(NOT _ifndef_sym STREQUAL _define_sym)
    message(FATAL_ERROR
      "scope-lab header policy violation: '${rel_display}' has mismatched include guard "
      "'${_ifndef_sym}' vs '${_define_sym}'.")
  endif()

  if(NOT _content MATCHES "(^|\n)[ \t]*#[ \t]*endif")
    message(FATAL_ERROR
      "scope-lab header policy violation: '${rel_display}' is missing closing '#endif'.")
  endif()
endfunction()

function(_scope_lab_verify_user_type_includes abs_path rel_display)
  file(READ "${abs_path}" _content)

  if(_content MATCHES "(^|\n)[ \t]*#[ \t]*include[ \t]*[<\"]([^>\"]*/)?systems/")
    message(FATAL_ERROR
      "scope-lab user_types policy violation: '${rel_display}' must be self-contained "
      "and must not include other 'systems/' headers.")
  endif()

  if(_content MATCHES "(^|\n)[ \t]*#[ \t]*include[ \t]*[<\"](isystem|plugin_registry)\\.h[>\"]")
    message(FATAL_ERROR
      "scope-lab user_types policy violation: '${rel_display}' must not include "
      "system-only headers ('isystem.h' or 'plugin_registry.h').")
  endif()

  if(_content MATCHES "(^|\n)[ \t]*#[ \t]*include[ \t]*\"\\.\\./")
    message(FATAL_ERROR
      "scope-lab user_types policy violation: '${rel_display}' must not use "
      "parent-relative includes ('../').")
  endif()

  # Enforce 3-root isolation: only ws/error/* base-lib headers may be included
  # in SCOPED_USER_TYPE_HEADERS (forbid ws/config/*, ws/bus/*, or other ws/*).
  file(STRINGS "${abs_path}" _ws_include_lines
    REGEX "^[ \t]*#[ \t]*include[ \t]*[<\"]ws/[^>\"]+[>\"]"
  )
  foreach(_inc_line IN LISTS _ws_include_lines)
    string(REGEX MATCH "[<\"]ws/[^>\"]+[>\"]" _inc_token "${_inc_line}")
    if(NOT _inc_token MATCHES "^[<\"]ws/error/" OR _inc_token MATCHES "\\.\\.")
      message(FATAL_ERROR
        "scope-lab user_types policy violation: '${rel_display}' includes '${_inc_token}'; "
        "only 'ws/error/*' base-library headers are permitted in SCOPED_USER_TYPE_HEADERS "
        "(non-ws-error base libraries such as ws/config/* or ws/bus/* must not leak into user_types.h).")
    endif()
  endforeach()
endfunction()

function(scope_lab_generate_user_types)
  set(_sys_inc_root "${CMAKE_SOURCE_DIR}/include/system")
  set(_gen_dir "${CMAKE_BINARY_DIR}/generated")
  set(_gen_user_dir "${_gen_dir}/include/user")
  set(_gen_checks_dir "${_gen_dir}/self_contain/user")
  file(MAKE_DIRECTORY "${_gen_user_dir}" "${_gen_checks_dir}")

  set(_concatenated_sections "")
  set(_self_contain_sources "")

  foreach(_rel_hdr IN LISTS SCOPED_USER_TYPE_HEADERS)
    set(_abs_hdr "${_sys_inc_root}/${_rel_hdr}")
    if(NOT EXISTS "${_abs_hdr}")
      message(FATAL_ERROR
        "SCOPED_USER_TYPE_HEADERS entry '${_rel_hdr}' not found at '${_abs_hdr}'. "
        "Entries must be relative to 'include/system/' (e.g., 'systems/hardware/hardware_types.h').")
    endif()
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_abs_hdr}")

    _scope_lab_verify_header_guard("${_abs_hdr}" "include/system/${_rel_hdr}")
    _scope_lab_verify_user_type_includes("${_abs_hdr}" "include/system/${_rel_hdr}")

    file(READ "${_abs_hdr}" _hdr_content)
    if(NOT _hdr_content MATCHES "\n$")
      string(APPEND _hdr_content "\n")
    endif()

    string(APPEND _concatenated_sections
      "\n// --- Begin verbatim: include/system/${_rel_hdr} ---\n"
      "${_hdr_content}"
      "// --- End verbatim: include/system/${_rel_hdr} ---\n"
    )

    # Individual self-containment compile check under user-only include root (ZERO include/system/).
    string(REGEX REPLACE "[^A-Za-z0-9_]" "_" _safe_name "${_rel_hdr}")
    set(_single_staging "${_gen_checks_dir}/single_${_safe_name}.h.in")
    set(_single_hdr "${_gen_checks_dir}/single_${_safe_name}.h")
    file(WRITE "${_single_staging}" "${_hdr_content}")
    configure_file("${_single_staging}" "${_single_hdr}" COPYONLY)

    set(_check_tmpl "${_gen_checks_dir}/check_${_safe_name}.cpp.in")
    set(_check_src "${_gen_checks_dir}/check_${_safe_name}.cpp")
    file(WRITE "${_check_tmpl}"
      "// Auto-generated self-containment check for include/system/${_rel_hdr}\n"
      "#include \"single_${_safe_name}.h\"\n"
    )
    configure_file("${_check_tmpl}" "${_check_src}" COPYONLY)
    list(APPEND _self_contain_sources "${_check_src}")
  endforeach()

  set(_user_types_staging "${_gen_dir}/user_types.h.in")
  set(_user_types_out "${_gen_user_dir}/user_types.h")
  file(WRITE "${_user_types_staging}"
    "#ifndef SCOPE_LAB_USER_USER_TYPES_H_\n"
    "#define SCOPE_LAB_USER_USER_TYPES_H_\n"
    "\n"
    "// Auto-generated from SCOPED_USER_TYPE_HEADERS (cmake/generate_user_types.cmake).\n"
    "// Do not edit by hand.\n"
    "// Contains verbatim copies of listed include/system/systems/<name>/<name>_types.h\n"
    "// headers with their named include guards preserved.\n"
    "${_concatenated_sections}"
    "\n"
    "#endif  // SCOPE_LAB_USER_USER_TYPES_H_\n"
  )
  configure_file("${_user_types_staging}" "${_user_types_out}" COPYONLY)

  # Always verify generated user_types.h itself is self-contained under user-only include root.
  set(_umbrella_tmpl "${_gen_checks_dir}/check_user_types_h.cpp.in")
  set(_umbrella_src "${_gen_checks_dir}/check_user_types_h.cpp")
  file(WRITE "${_umbrella_tmpl}"
    "// Auto-generated self-containment check for generated user_types.h\n"
    "#include <user_types.h>\n"
  )
  configure_file("${_umbrella_tmpl}" "${_umbrella_src}" COPYONLY)
  list(APPEND _self_contain_sources "${_umbrella_src}")

  add_library(scope_lab_user_headers_self_contained OBJECT ${_self_contain_sources})
  target_link_libraries(scope_lab_user_headers_self_contained PRIVATE scope_lab::user_headers)
  scope_lab_apply_warnings(scope_lab_user_headers_self_contained)
endfunction()
