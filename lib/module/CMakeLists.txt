# Module system component: Node.js-compatible CommonJS loader.
#
# The loader is JavaScript (src/modules/module/js/loader.js) precompiled to
# QuickJS bytecode; the C side supplies filesystem/compiler primitives, the
# builtin module registry and the main-module entry point.
#
# Products (build/module/):
#   lib/libjsrt_module.a
jsrt_component(module)

set(MODULE_SRC "${RUNTIME_ROOT_DIR}/src/modules/module")
jsrt_fail_if_missing("${MODULE_SRC}/js/loader.js" "Module system sources are missing")

jsrt_precompile_js(MODULE_LOADER_QBC_C jsrt_module_loader
  "${MODULE_SRC}/js/loader.js")
jsrt_precompile_cjs_js(MODULE_BUILTIN_QBC_C jsrt_module_builtin
  "${MODULE_SRC}/js/module_builtin.js")

add_library(jsrt_module STATIC
  "${MODULE_SRC}/src/module_system.c"
  "${MODULE_LOADER_QBC_C}"
  "${MODULE_BUILTIN_QBC_C}")
set_target_properties(jsrt_module PROPERTIES OUTPUT_NAME jsrt_module)
target_include_directories(jsrt_module
  PUBLIC
    "$<BUILD_INTERFACE:${MODULE_SRC}>"
    "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/runtime>"
    "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/runtime/internal>"
    "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/runtime/include>")
target_link_libraries(jsrt_module PUBLIC jsrt::quickjs)
jsrt_c_options(jsrt_module)
jsrt_precompile_depends(jsrt_module)

add_library(jsrt::module ALIAS jsrt_module)
