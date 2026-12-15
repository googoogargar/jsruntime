# node:wasm builtin module: WAMR interpreter + WebAssembly JS API.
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
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/runtime/include>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/3rdParty/wamr/core/iwasm/include>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/3rdParty/wamr/core/iwasm/interpreter>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/3rdParty/wamr/core/iwasm/common>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/3rdParty/wamr/core/shared/platform/include>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/3rdParty/wamr/core/shared/utils>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/3rdParty/wamr/core>")
if(RUNTIME_PLATFORM STREQUAL "android")
  target_include_directories(jsrt_wasm PRIVATE
    "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/3rdParty/wamr/core/shared/platform/android>")
else()
  target_include_directories(jsrt_wasm PRIVATE
    "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/3rdParty/wamr/core/shared/platform/linux>")
endif()
target_link_libraries(jsrt_wasm PUBLIC jsrt::module jsrt::wamr)
jsrt_c_options(jsrt_wasm)
jsrt_precompile_depends(jsrt_wasm)

add_library(jsrt::wasm ALIAS jsrt_wasm)
