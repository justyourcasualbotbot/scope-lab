# Declares optional SCOPED_PLUGIN_<NAME> toggles and generates
# build/<preset>/generated/include/system/plugin_registry.h via configure_file().
#
# List variables maintained in caller scope:
#   SCOPED_DECLARED_PLUGINS — all plugin identifiers declared via scope_lab_declare_plugin()
#   SCOPED_ENABLED_PLUGINS  — subset enabled in the active preset (empty when SCOPED_ENABLE_PLUGINS=OFF)
#
# Generated C++ macros / API in <plugin_registry.h>:
#   SCOPED_PLUGIN_ENABLED_<NAME>       (1 or 0 for each declared plugin)
#   SCOPED_FOR_EACH_ENABLED_PLUGIN(X)  (invokes X(name) for every enabled plugin)
#   SCOPED_REGISTER_PLUGIN(name, fn)   (constructs a ws::PluginRegistryEntry)
#   ws::enabled_plugins()              (constexpr std::span<const std::string_view>)

function(scope_lab_declare_plugin plugin_name default_on description)
  if(NOT plugin_name MATCHES "^[A-Z][A-Z0-9_]*$")
    message(FATAL_ERROR
      "scope_lab_declare_plugin: plugin name '${plugin_name}' must be UPPER_SNAKE_CASE.")
  endif()

  option("SCOPED_PLUGIN_${plugin_name}" "${description}" ${default_on})

  set(_declared "${SCOPED_DECLARED_PLUGINS}")
  list(APPEND _declared "${plugin_name}")
  list(REMOVE_DUPLICATES _declared)
  set(SCOPED_DECLARED_PLUGINS "${_declared}" PARENT_SCOPE)

  set(_enabled "${SCOPED_ENABLED_PLUGINS}")
  if(SCOPED_ENABLE_PLUGINS AND SCOPED_PLUGIN_${plugin_name})
    list(APPEND _enabled "${plugin_name}")
    list(REMOVE_DUPLICATES _enabled)
  endif()
  set(SCOPED_ENABLED_PLUGINS "${_enabled}" PARENT_SCOPE)
endfunction()

function(scope_lab_generate_plugin_registry)
  set(_gen_dir "${CMAKE_BINARY_DIR}/generated")
  set(_gen_sys_dir "${_gen_dir}/include/system")
  set(_gen_checks_dir "${_gen_dir}/self_contain/system")
  file(MAKE_DIRECTORY "${_gen_sys_dir}" "${_gen_checks_dir}")

  set(_flag_defines "")
  foreach(_plugin IN LISTS SCOPED_DECLARED_PLUGINS)
    if(SCOPED_ENABLE_PLUGINS AND SCOPED_PLUGIN_${_plugin})
      string(APPEND _flag_defines "#define SCOPED_PLUGIN_ENABLED_${_plugin} 1\n")
    else()
      string(APPEND _flag_defines "#define SCOPED_PLUGIN_ENABLED_${_plugin} 0\n")
    endif()
  endforeach()

  set(_x_macro_body "")
  set(_array_entries "")
  list(LENGTH SCOPED_ENABLED_PLUGINS _enabled_count)
  set(_idx 0)
  foreach(_plugin IN LISTS SCOPED_ENABLED_PLUGINS)
    string(TOLOWER "${_plugin}" _plugin_lower)
    string(APPEND _x_macro_body " \\\n  X(${_plugin_lower})")
    if(_idx GREATER 0)
      string(APPEND _array_entries ", ")
    endif()
    string(APPEND _array_entries "\"${_plugin_lower}\"")
    math(EXPR _idx "${_idx} + 1")
  endforeach()

  if(_enabled_count GREATER 0)
    string(CONCAT _enabled_array_decl
      "inline constexpr std::array<std::string_view, ${_enabled_count}> kEnabledPlugins = {${_array_entries}};\n"
      "\n"
      "[[nodiscard]] constexpr std::span<const std::string_view> enabled_plugins() noexcept {\n"
      "  return kEnabledPlugins;\n"
      "}\n"
    )
  else()
    string(CONCAT _enabled_array_decl
      "inline constexpr std::array<std::string_view, 0> kEnabledPlugins = {};\n"
      "\n"
      "[[nodiscard]] constexpr std::span<const std::string_view> enabled_plugins() noexcept {\n"
      "  return {};\n"
      "}\n"
    )
  endif()

  set(SCOPED_PLUGIN_FLAG_DEFINES "${_flag_defines}")
  set(SCOPED_PLUGIN_X_MACRO_BODY "${_x_macro_body}")
  set(SCOPED_PLUGIN_ENABLED_COUNT "${_enabled_count}")
  set(SCOPED_PLUGIN_ENABLED_ARRAY_DECL "${_enabled_array_decl}")

  set(_tmpl "${_gen_dir}/plugin_registry.h.in")
  set(_out "${_gen_sys_dir}/plugin_registry.h")
  file(WRITE "${_tmpl}"
    "#ifndef SCOPE_LAB_SYSTEM_PLUGIN_REGISTRY_H_\n"
    "#define SCOPE_LAB_SYSTEM_PLUGIN_REGISTRY_H_\n"
    "\n"
    "// Auto-generated plugin registry header from cmake/generate_plugin_registry.cmake.\n"
    "// Do not edit by hand.\n"
    "\n"
    "#include <array>\n"
    "#include <cstddef>\n"
    "#include <memory>\n"
    "#include <span>\n"
    "#include <string_view>\n"
    "\n"
    "#include <isystem.h>\n"
    "\n"
    "@SCOPED_PLUGIN_FLAG_DEFINES@"
    "#define SCOPED_FOR_EACH_ENABLED_PLUGIN(X)@SCOPED_PLUGIN_X_MACRO_BODY@\n"
    "\n"
    "#define SCOPED_REGISTER_PLUGIN(plugin_name, factory_fn) \\\n"
    "  ::ws::PluginRegistryEntry { (plugin_name), (factory_fn) }\n"
    "\n"
    "namespace ws {\n"
    "\n"
    "using PluginFactoryFn = std::unique_ptr<ISystem> (*)();\n"
    "\n"
    "struct PluginRegistryEntry {\n"
    "  std::string_view name;\n"
    "  PluginFactoryFn create = nullptr;\n"
    "};\n"
    "\n"
    "inline constexpr std::size_t kEnabledPluginCount = @SCOPED_PLUGIN_ENABLED_COUNT@U;\n"
    "@SCOPED_PLUGIN_ENABLED_ARRAY_DECL@"
    "}  // namespace ws\n"
    "\n"
    "#endif  // SCOPE_LAB_SYSTEM_PLUGIN_REGISTRY_H_\n"
  )
  configure_file("${_tmpl}" "${_out}" @ONLY)

  # Self-containment compile checks for system base headers (isystem.h & plugin_registry.h)
  _scope_lab_verify_header_guard("${CMAKE_SOURCE_DIR}/include/system/isystem.h" "include/system/isystem.h")

  set(_check_isys_tmpl "${_gen_checks_dir}/check_isystem_h.cpp.in")
  set(_check_isys_src "${_gen_checks_dir}/check_isystem_h.cpp")
  file(WRITE "${_check_isys_tmpl}"
    "// Auto-generated self-containment check for include/system/isystem.h\n"
    "#include <isystem.h>\n"
  )
  configure_file("${_check_isys_tmpl}" "${_check_isys_src}" COPYONLY)

  set(_check_reg_tmpl "${_gen_checks_dir}/check_plugin_registry_h.cpp.in")
  set(_check_reg_src "${_gen_checks_dir}/check_plugin_registry_h.cpp")
  file(WRITE "${_check_reg_tmpl}"
    "// Auto-generated self-containment check for generated plugin_registry.h\n"
    "#include <plugin_registry.h>\n"
  )
  configure_file("${_check_reg_tmpl}" "${_check_reg_src}" COPYONLY)

  add_library(scope_lab_system_headers_self_contained OBJECT
    "${_check_isys_src}"
    "${_check_reg_src}"
  )
  target_link_libraries(scope_lab_system_headers_self_contained PRIVATE scope_lab::system_headers)
  scope_lab_apply_warnings(scope_lab_system_headers_self_contained)
endfunction()
