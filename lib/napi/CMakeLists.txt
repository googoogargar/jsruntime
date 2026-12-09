# node:napi builtin module: N-API subset + .node dlopen loader.
#
# Products (build/napi/):
#   lib/libjsrt_napi.a
jsrt_component(napi)

set(NAPI_SRC "${RUNTIME_ROOT_DIR}/src/modules/napi")
jsrt_precompile_cjs_js(NAPI_QBC_C jsrt_napi_qbc "${NAPI_SRC}/js/napi.js")

add_library(jsrt_napi STATIC
  "${NAPI_SRC}/src/napi.c"
  "${NAPI_QBC_C}")
set_target_properties(jsrt_napi PROPERTIES OUTPUT_NAME jsrt_napi)
target_include_directories(jsrt_napi PUBLIC
  "$<BUILD_INTERFACE:${NAPI_SRC}>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/3rdParty/node-api-headers/include>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/modules>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/modules/module>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/runtime>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/runtime/internal>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/runtime/include>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/threadpool>")
target_link_libraries(jsrt_napi PUBLIC jsrt::module ${CMAKE_DL_LIBS})
jsrt_c_options(jsrt_napi)
jsrt_precompile_depends(jsrt_napi)

add_library(jsrt::napi ALIAS jsrt_napi)
