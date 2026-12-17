# Tier-1 analysis plugins wired strictly behind two-level compile-time toggles.
# When SCOPED_ENABLE_PLUGINS=OFF (minimal preset), zero plugin sources are
# compiled or linked into ws-sys-analysis.

if(SCOPED_ENABLE_PLUGINS AND SCOPED_PLUGIN_BASIC_VOLTAGE)
  target_sources(ws-sys-analysis PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/basic_voltage.cpp"
  )
  target_compile_definitions(ws-sys-analysis PRIVATE
    SCOPED_PLUGIN_IMPL_BASIC_VOLTAGE=1
  )
endif()

if(SCOPED_ENABLE_PLUGINS AND SCOPED_PLUGIN_TIMING_EDGES)
  target_sources(ws-sys-analysis PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/timing_edges.cpp"
  )
  target_compile_definitions(ws-sys-analysis PRIVATE
    SCOPED_PLUGIN_IMPL_TIMING_EDGES=1
  )
endif()

if(SCOPED_ENABLE_PLUGINS AND SCOPED_PLUGIN_GPIO_EVENTS)
  target_sources(ws-sys-analysis PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/gpio_events.cpp"
  )
  target_compile_definitions(ws-sys-analysis PRIVATE
    SCOPED_PLUGIN_IMPL_GPIO_EVENTS=1
  )
endif()
