# Strict compiler warning and static-analysis helpers for scope-lab project targets.
# Third-party and workspace base-library targets are excluded from these flags and
# included as SYSTEM so external headers do not trigger project -Werror failures.

function(scope_lab_apply_warnings target_name)
  if(NOT TARGET "${target_name}")
    message(FATAL_ERROR "scope_lab_apply_warnings: target '${target_name}' does not exist")
  endif()

  set_target_properties("${target_name}" PROPERTIES
    CXX_STANDARD 23
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
    CXX_SCAN_FOR_MODULES OFF
  )

  if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options("${target_name}" PRIVATE
      -Wall
      -Wextra
      -Wpedantic
      -Werror
    )
  endif()

  if(SCOPED_ENABLE_CLANG_TIDY)
    find_program(SCOPED_CLANG_TIDY_EXE NAMES clang-tidy REQUIRED)
    set(_tidy_cmd "${SCOPED_CLANG_TIDY_EXE}" "--warnings-as-errors=*")
    set(_header_filter "^${CMAKE_SOURCE_DIR}/(include|src|cli)/")
    list(APPEND _tidy_cmd "--header-filter=${_header_filter}")
    if(NOT EXISTS "${CMAKE_SOURCE_DIR}/.clang-tidy")
      list(APPEND _tidy_cmd
        "-checks=-*,bugprone-*,clang-analyzer-*,modernize-*,performance-*,readability-*,-modernize-use-trailing-return-type,-readability-magic-numbers,-readability-identifier-length,-readability-convert-member-functions-to-static,-bugprone-easily-swappable-parameters,-misc-include-cleaner"
        "--config={CheckOptions: [{key: readability-function-cognitive-complexity.IgnoreMacros, value: true}]}"
      )
    endif()
    set_target_properties("${target_name}" PROPERTIES
      CXX_CLANG_TIDY "${_tidy_cmd}"
    )
  endif()
endfunction()
