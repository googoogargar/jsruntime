# node:process builtin module (POSIX/Android primitives + bytecode).
#
# Products (build/process/):
#   lib/libjsrt_process.a
jsrt_component(process)

set(PROCESS_SRC "${RUNTIME_ROOT_DIR}/src/modules/process")
jsrt_precompile_cjs_js(PROCESS_QBC_C jsrt_process_qbc "${PROCESS_SRC}/js/process.js")

add_library(jsrt_process STATIC
  "${PROCESS_SRC}/src/process.c"
  "${PROCESS_QBC_C}")
set_target_properties(jsrt_process PROPERTIES OUTPUT_NAME jsrt_process)
target_include_directories(jsrt_process PUBLIC
  "$<BUILD_INTERFACE:${PROCESS_SRC}>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/modules>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/modules/module>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/runtime>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/runtime/internal>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/runtime/include>")
target_link_libraries(jsrt_process PUBLIC jsrt::module)
jsrt_c_options(jsrt_process)
jsrt_precompile_depends(jsrt_process)

add_library(jsrt::process ALIAS jsrt_process)
