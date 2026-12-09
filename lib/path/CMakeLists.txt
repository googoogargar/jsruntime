# node:path builtin module (POSIX implementation, precompiled to bytecode).
#
# Products (build/path/):
#   lib/libjsrt_path.a
jsrt_component(path)

set(PATH_SRC "${RUNTIME_ROOT_DIR}/src/modules/path")
jsrt_precompile_cjs_js(PATH_QBC_C jsrt_path_qbc "${PATH_SRC}/js/path.js")

add_library(jsrt_path STATIC
  "${PATH_SRC}/src/path.c"
  "${PATH_QBC_C}")
set_target_properties(jsrt_path PROPERTIES OUTPUT_NAME jsrt_path)
target_include_directories(jsrt_path PUBLIC
  "$<BUILD_INTERFACE:${PATH_SRC}>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/modules>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/modules/module>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/runtime>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/runtime/internal>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/runtime/include>")
target_link_libraries(jsrt_path PUBLIC jsrt::module)
jsrt_c_options(jsrt_path)
jsrt_precompile_depends(jsrt_path)

add_library(jsrt::path ALIAS jsrt_path)
