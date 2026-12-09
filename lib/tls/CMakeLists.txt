# node:tls builtin module: TLS client sockets via Java JSSE (JNI).
#
# Products (build/tls/):
#   lib/libjsrt_tls.a
jsrt_component(tls)

set(TLS_SRC "${RUNTIME_ROOT_DIR}/src/modules/tls")
jsrt_precompile_cjs_js(TLS_QBC_C jsrt_tls_qbc "${TLS_SRC}/js/tls.js")

add_library(jsrt_tls STATIC
  "${TLS_SRC}/src/tls.c"
  "${TLS_QBC_C}")
set_target_properties(jsrt_tls PROPERTIES OUTPUT_NAME jsrt_tls)
target_include_directories(jsrt_tls PUBLIC
  "$<BUILD_INTERFACE:${TLS_SRC}>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/modules>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/modules/module>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/runtime>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/runtime/internal>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/runtime/include>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/threadpool>")
include(FindJniHeaders)
if(JSRT_JNI_FOUND)
  target_include_directories(jsrt_tls PRIVATE ${JSRT_JNI_INCLUDE_DIRS})
endif()
target_link_libraries(jsrt_tls PUBLIC jsrt::module Threads::Threads)
jsrt_c_options(jsrt_tls)
jsrt_precompile_depends(jsrt_tls)

add_library(jsrt::tls ALIAS jsrt_tls)
