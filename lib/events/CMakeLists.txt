# node:events builtin module (JavaScript, precompiled to bytecode).
#
# Products (build/events/):
#   lib/libjsrt_events.a
jsrt_component(events)

set(EVENTS_SRC "${RUNTIME_ROOT_DIR}/src/modules/events")
jsrt_precompile_cjs_js(EVENTS_QBC_C jsrt_events_qbc "${EVENTS_SRC}/js/events.js")

add_library(jsrt_events STATIC
  "${EVENTS_SRC}/src/events.c"
  "${EVENTS_QBC_C}")
set_target_properties(jsrt_events PROPERTIES OUTPUT_NAME jsrt_events)
target_include_directories(jsrt_events PUBLIC
  "$<BUILD_INTERFACE:${EVENTS_SRC}>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/modules>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/modules/module>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/runtime>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/runtime/internal>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/runtime/include>")
target_link_libraries(jsrt_events PUBLIC jsrt::module)
jsrt_c_options(jsrt_events)
jsrt_precompile_depends(jsrt_events)

add_library(jsrt::events ALIAS jsrt_events)
