# node:wasm builtin module: wasm3 interpreter + WebAssembly JS API.
#
# Products (build/wasm/):
#   lib/libjsrt_wasm.a
jsrt_component(wasm)

set(WASM_MODULE_SRC "${RUNTIME_ROOT_DIR}/src/modules/wasm")
jsrt_precompile_cjs_js(WASM_QBC_C jsrt_wasm_qbc "${WASM_MODULE_SRC}/js/wasm_module.js")

add_library(jsrt_wasm STATIC
  "${WASM_MODULE_SRC}/src/wasm_module.c"
  "${WASM_QBC_C}")
set_target_properties(jsrt_wasm PROPERTIES OUTPUT_NAME jsrt_wasm)
target_include_directories(jsrt_wasm PUBLIC
  "$<BUILD_INTERFACE:${WASM_MODULE_SRC}>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/modules>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/modules/module>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/runtime>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/runtime/internal>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/runtime/include>")
target_link_libraries(jsrt_wasm PUBLIC jsrt::module jsrt::wasm3)
jsrt_c_options(jsrt_wasm)
jsrt_precompile_depends(jsrt_wasm)

add_library(jsrt::wasm ALIAS jsrt_wasm)
