# node:http builtin module: llhttp-backed server-side HTTP/1.1.
#
# Products (build/http/):
#   lib/libjsrt_http.a
jsrt_component(http)

set(HTTP_SRC "${RUNTIME_ROOT_DIR}/src/modules/http")
jsrt_precompile_cjs_js(HTTP_QBC_C jsrt_http_qbc "${HTTP_SRC}/js/http.js")

add_library(jsrt_http STATIC
  "${HTTP_SRC}/src/http.c"
  "${HTTP_SRC}/src/http_parser.c"
  "${HTTP_SRC}/src/http_client.c"
  "${HTTP_QBC_C}")
set_target_properties(jsrt_http PROPERTIES OUTPUT_NAME jsrt_http)
target_include_directories(jsrt_http PUBLIC
  "$<BUILD_INTERFACE:${HTTP_SRC}>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/modules>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/modules/module>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/runtime>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/runtime/internal>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/runtime/include>")
target_link_libraries(jsrt_http PUBLIC jsrt::module jsrt::llhttp)
include(FindJniHeaders)
if(JSRT_JNI_FOUND)
  target_include_directories(jsrt_http PRIVATE ${JSRT_JNI_INCLUDE_DIRS})
endif()
jsrt_c_options(jsrt_http)
jsrt_precompile_depends(jsrt_http)

add_library(jsrt::http ALIAS jsrt_http)
