# node:sqlite builtin module (the SQLite dependency itself is lib/sqlite).
#
# Products (build/sqlite_module/):
#   lib/libjsrt_sqlite_module.a
jsrt_component(sqlite_module)

set(SQLITE_MODULE_SRC "${RUNTIME_ROOT_DIR}/src/modules/sqlite_module")
jsrt_precompile_cjs_js(SQLITE_QBC_C jsrt_sqlite_module_qbc
  "${SQLITE_MODULE_SRC}/js/sqlite_module.js")

add_library(jsrt_sqlite_module STATIC
  "${SQLITE_MODULE_SRC}/src/sqlite_module.c"
  "${SQLITE_QBC_C}")
set_target_properties(jsrt_sqlite_module PROPERTIES OUTPUT_NAME jsrt_sqlite_module)
target_include_directories(jsrt_sqlite_module PUBLIC
  "$<BUILD_INTERFACE:${SQLITE_MODULE_SRC}>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/modules>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/modules/module>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/runtime>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/runtime/internal>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/runtime/include>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/threadpool>")
target_link_libraries(jsrt_sqlite_module PUBLIC jsrt::module jsrt::sqlite Threads::Threads)
jsrt_c_options(jsrt_sqlite_module)
jsrt_precompile_depends(jsrt_sqlite_module)

add_library(jsrt::sqlite_module ALIAS jsrt_sqlite_module)
