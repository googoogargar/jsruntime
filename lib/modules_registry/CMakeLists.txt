# Builtin module registry: wires every builtin module subproject into a single
# install hook called by the runtime core.
#
# The registry C file is generated from JSRT_BUILTIN_MODULES (top-level
# CMakeLists.txt), so adding a module does not require touching the runtime.
#
# Products (build/modules_registry/):
#   lib/libjsrt_modules_registry.a
jsrt_component(modules_registry)

set(REGISTRY_GEN_DIR "${CMAKE_CURRENT_BINARY_DIR}/gen")
file(MAKE_DIRECTORY "${REGISTRY_GEN_DIR}")

set(_registry "#include \"internal/builtin_modules.h\"\n")
foreach(entry IN LISTS JSRT_BUILTIN_MODULES)
  string(REPLACE "|" ";" _parts "${entry}")
  list(GET _parts 0 _component)
  string(APPEND _registry "#include \"${_component}/module.h\"\n")
endforeach()
string(APPEND _registry "\nint jsrt_builtin_modules_install(jsrt_context_t *context) {\n")
foreach(entry IN LISTS JSRT_BUILTIN_MODULES)
  string(REPLACE "|" ";" _parts "${entry}")
  list(GET _parts 0 _component)
  list(GET _parts 1 _module)
  string(APPEND _registry
    "  if (jsrt_module_register_provider(context, \"node:${_module}\", jsrt_${_component}_install) != 0) {\n    return -1;\n  }\n")
endforeach()
string(APPEND _registry "  return 0;\n}\n")

set(REGISTRY_C "${REGISTRY_GEN_DIR}/builtin_modules_registry.c")
file(WRITE "${REGISTRY_C}" "${_registry}")

add_library(jsrt_modules_registry STATIC "${REGISTRY_C}")
set_target_properties(jsrt_modules_registry PROPERTIES
  OUTPUT_NAME jsrt_modules_registry)
target_include_directories(jsrt_modules_registry PUBLIC
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/modules/registry>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/modules>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/runtime>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/runtime/internal>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/runtime/include>")
target_link_libraries(jsrt_modules_registry PUBLIC jsrt::module)
foreach(entry IN LISTS JSRT_BUILTIN_MODULES)
  string(REPLACE "|" ";" _parts "${entry}")
  list(GET _parts 0 _component)
  target_link_libraries(jsrt_modules_registry PUBLIC jsrt::${_component})
endforeach()
jsrt_c_options(jsrt_modules_registry)

add_library(jsrt::modules_registry ALIAS jsrt_modules_registry)
