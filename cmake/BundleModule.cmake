# jsrt_bundle_module(<name> <bundle-path> [MODULE_NAME <specifier>])
#
# Creates a builtin module whose JavaScript source is a build-time npm bundle.
function(jsrt_bundle_module name bundle)
  cmake_parse_arguments(ARG "" "MODULE_NAME" "" ${ARGN})
  if(NOT ARG_MODULE_NAME)
    set(ARG_MODULE_NAME ${name})
  endif()
  jsrt_component(${name})
  set(_module_src "${RUNTIME_ROOT_DIR}/src/modules/${name}")
  jsrt_fail_if_missing("${_module_src}/src/${name}.c"
    "Bundle module ${name} is missing its C glue")
  jsrt_fail_if_missing("${bundle}" "Bundle ${bundle} has not been generated")
  jsrt_precompile_cjs_js(${name}_QBC_C jsrt_${name}_qbc "${bundle}")
  add_library(jsrt_${name} STATIC
    "${_module_src}/src/${name}.c"
    ${${name}_QBC_C})
  set_target_properties(jsrt_${name} PROPERTIES OUTPUT_NAME jsrt_${name})
  target_include_directories(jsrt_${name} PUBLIC
    "$<BUILD_INTERFACE:${_module_src}>"
    "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/modules>"
    "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/modules/module>"
    "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/runtime>"
    "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/runtime/internal>"
    "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/runtime/include>")
  target_link_libraries(jsrt_${name} PUBLIC jsrt::module)
  jsrt_c_options(jsrt_${name})
  jsrt_precompile_depends(jsrt_${name})
  add_dependencies(jsrt_${name} jsrt_npm_bundles)
  add_library(jsrt::${name} ALIAS jsrt_${name})
endfunction()
