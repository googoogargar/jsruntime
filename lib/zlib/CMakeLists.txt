# node:zlib builtin module: zlib (system), brotli and zstd (vendored).
#
# Products (build/zlib/):
#   lib/libjsrt_zlib.a
jsrt_component(zlib)

set(ZLIB_MODULE_SRC "${RUNTIME_ROOT_DIR}/src/modules/zlib")
jsrt_precompile_cjs_js(ZLIB_QBC_C jsrt_zlib_qbc "${ZLIB_MODULE_SRC}/js/zlib_module.js")

add_library(jsrt_zlib STATIC
  "${ZLIB_MODULE_SRC}/src/zlib_module.c"
  "${ZLIB_QBC_C}")
set_target_properties(jsrt_zlib PROPERTIES OUTPUT_NAME jsrt_zlib)
target_include_directories(jsrt_zlib PUBLIC
  "$<BUILD_INTERFACE:${ZLIB_MODULE_SRC}>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/modules>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/modules/module>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/runtime>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/runtime/internal>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/runtime/include>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/threadpool>")
find_package(ZLIB REQUIRED)
target_link_libraries(jsrt_zlib PUBLIC jsrt::module jsrt::zstd jsrt::brotli ZLIB::ZLIB Threads::Threads)
jsrt_c_options(jsrt_zlib)
jsrt_precompile_depends(jsrt_zlib)

add_library(jsrt::zlib ALIAS jsrt_zlib)
