# node:child_process builtin module: JNI Runtime.exec() bridge.
#
# Products (build/child_process/):
#   lib/libjsrt_child_process.a
jsrt_component(child_process)

set(CHILD_PROCESS_SRC "${RUNTIME_ROOT_DIR}/src/modules/child_process")
jsrt_precompile_cjs_js(CHILD_PROCESS_QBC_C jsrt_child_process_qbc
  "${CHILD_PROCESS_SRC}/js/child_process.js")

add_library(jsrt_child_process STATIC
  "${CHILD_PROCESS_SRC}/src/child_process.c"
  "${CHILD_PROCESS_QBC_C}")
set_target_properties(jsrt_child_process PROPERTIES OUTPUT_NAME jsrt_child_process)
target_include_directories(jsrt_child_process PUBLIC
  "$<BUILD_INTERFACE:${CHILD_PROCESS_SRC}>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/modules>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/modules/module>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/runtime>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/runtime/internal>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/runtime/include>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/threadpool>")
include(FindJniHeaders)
if(JSRT_JNI_FOUND)
  target_include_directories(jsrt_child_process PRIVATE ${JSRT_JNI_INCLUDE_DIRS})
endif()
target_link_libraries(jsrt_child_process PUBLIC jsrt::module Threads::Threads)
jsrt_c_options(jsrt_child_process)
jsrt_precompile_depends(jsrt_child_process)

add_library(jsrt::child_process ALIAS jsrt_child_process)
