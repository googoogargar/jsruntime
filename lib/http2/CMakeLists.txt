# node:http2 builtin module: h2c server on nghttp2 + net sockets/epoll.
#
# Products (build/http2/):
#   lib/libjsrt_http2.a
jsrt_component(http2)

set(HTTP2_SRC "${RUNTIME_ROOT_DIR}/src/modules/http2")
jsrt_precompile_cjs_js(HTTP2_QBC_C jsrt_http2_qbc "${HTTP2_SRC}/js/http2.js")

add_library(jsrt_http2 STATIC
  "${HTTP2_SRC}/src/http2.c"
  "${HTTP2_QBC_C}")
set_target_properties(jsrt_http2 PROPERTIES OUTPUT_NAME jsrt_http2)
target_include_directories(jsrt_http2 PUBLIC
  "$<BUILD_INTERFACE:${HTTP2_SRC}>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/modules>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/modules/module>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/runtime>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/runtime/internal>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/runtime/include>")
target_link_libraries(jsrt_http2 PUBLIC jsrt::module jsrt::nghttp2)
jsrt_c_options(jsrt_http2)
jsrt_precompile_depends(jsrt_http2)

add_library(jsrt::http2 ALIAS jsrt_http2)
