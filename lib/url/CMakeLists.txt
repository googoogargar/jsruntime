# node:url builtin module: ada-backed native bridge (C++) + precompiled JS.
#
# Products (build/url/):
#   lib/libjsrt_url.a
jsrt_component(url)

set(URL_SRC "${RUNTIME_ROOT_DIR}/src/modules/url")
jsrt_precompile_cjs_js(URL_QBC_C jsrt_url_qbc "${URL_SRC}/js/url.js")

add_library(jsrt_url STATIC
  "${URL_SRC}/src/url.c"
  "${URL_SRC}/src/url_native.cpp"
  "${URL_QBC_C}")
set_target_properties(jsrt_url PROPERTIES OUTPUT_NAME jsrt_url)
target_include_directories(jsrt_url
  PUBLIC
    "$<BUILD_INTERFACE:${URL_SRC}>"
    "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/modules>"
    "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/modules/module>"
    "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/runtime>"
    "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/runtime/internal>"
    "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/runtime/include>"
  PRIVATE
    "${URL_SRC}/src")
target_link_libraries(jsrt_url PUBLIC jsrt::module jsrt::ada)
jsrt_cxx_options(jsrt_url)
jsrt_precompile_depends(jsrt_url)

add_library(jsrt::url ALIAS jsrt_url)
