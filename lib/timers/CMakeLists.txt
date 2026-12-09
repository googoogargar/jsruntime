# node:timers builtin module (event-loop backed, native glue + bytecode).
#
# Products (build/timers/):
#   lib/libjsrt_timers.a
jsrt_component(timers)

set(TIMERS_SRC "${RUNTIME_ROOT_DIR}/src/modules/timers")
jsrt_precompile_cjs_js(TIMERS_QBC_C jsrt_timers_qbc "${TIMERS_SRC}/js/timers.js")

add_library(jsrt_timers STATIC
  "${TIMERS_SRC}/src/timers.c"
  "${TIMERS_QBC_C}")
set_target_properties(jsrt_timers PROPERTIES OUTPUT_NAME jsrt_timers)
target_include_directories(jsrt_timers PUBLIC
  "$<BUILD_INTERFACE:${TIMERS_SRC}>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/modules>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/modules/module>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/runtime>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/runtime/internal>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/runtime/include>")
target_link_libraries(jsrt_timers PUBLIC jsrt::module)
jsrt_c_options(jsrt_timers)
jsrt_precompile_depends(jsrt_timers)

add_library(jsrt::timers ALIAS jsrt_timers)
