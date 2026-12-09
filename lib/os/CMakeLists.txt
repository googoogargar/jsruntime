# node:os builtin module: platform primitives (C) + precompiled JS.
#
# Products (build/os/):
#   lib/libjsrt_os.a
jsrt_component(os)

set(OS_SRC "${RUNTIME_ROOT_DIR}/src/modules/os")
jsrt_precompile_cjs_js(OS_QBC_C jsrt_os_qbc "${OS_SRC}/js/os.js")

add_library(jsrt_os STATIC
  "${OS_SRC}/src/os.c"
  "${OS_QBC_C}")
set_target_properties(jsrt_os PROPERTIES OUTPUT_NAME jsrt_os)
target_include_directories(jsrt_os PUBLIC
  "$<BUILD_INTERFACE:${OS_SRC}>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/modules>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/modules/module>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/runtime>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/runtime/internal>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/runtime/include>")
target_link_libraries(jsrt_os PUBLIC jsrt::module)
jsrt_c_options(jsrt_os)
jsrt_precompile_depends(jsrt_os)

add_library(jsrt::os ALIAS jsrt_os)
