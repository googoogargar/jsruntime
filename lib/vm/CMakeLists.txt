# node:vm builtin module: realm contexts (C) + precompiled JS.
#
# Products (build/vm/):
#   lib/libjsrt_vm.a
jsrt_component(vm)

set(VM_SRC "${RUNTIME_ROOT_DIR}/src/modules/vm")
jsrt_precompile_cjs_js(VM_QBC_C jsrt_vm_qbc "${VM_SRC}/js/vm.js")

add_library(jsrt_vm STATIC
  "${VM_SRC}/src/vm.c"
  "${VM_QBC_C}")
set_target_properties(jsrt_vm PROPERTIES OUTPUT_NAME jsrt_vm)
target_include_directories(jsrt_vm PUBLIC
  "$<BUILD_INTERFACE:${VM_SRC}>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/modules>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/modules/module>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/runtime>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/runtime/internal>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/runtime/include>")
target_link_libraries(jsrt_vm PUBLIC jsrt::module)
jsrt_c_options(jsrt_vm)
jsrt_precompile_depends(jsrt_vm)

add_library(jsrt::vm ALIAS jsrt_vm)
