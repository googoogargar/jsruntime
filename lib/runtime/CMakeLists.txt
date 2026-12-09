# Runtime core component: QuickJS context + event loop + JavaScript bootstrap.
#
# Products (build/runtime/):
#   include/jsrt/loop.h        the only public header added by the runtime
#   lib/libjsruntime.so        runtime shared library (host: testable .so)
#   bin/                       (JNI host helpers later)

jsrt_component(runtime)

set(RUNTIME_SRC "${RUNTIME_ROOT_DIR}/src/runtime")
set(RUNTIME_GEN "${CMAKE_CURRENT_BINARY_DIR}/gen")

jsrt_fail_if_missing("${RUNTIME_SRC}/src/loop.c" "Runtime core sources are missing")

# --- Bytecode compilation ---------------------------------------------------
set(BOOTSTRAP_JS "${RUNTIME_SRC}/js/bootstrap.js")
jsrt_precompile_js(BOOTSTRAP_QBC_C jsrt_bootstrap "${BOOTSTRAP_JS}")

# --- Library ----------------------------------------------------------------
add_library(jsrt_runtime SHARED
  "${RUNTIME_SRC}/src/loop.c"
  "${RUNTIME_SRC}/src/context.c"
  "${RUNTIME_SRC}/src/esm_loader.c"
  "${RUNTIME_SRC}/src/jni_bridge.c"
  "${RUNTIME_SRC}/src/shadowrealm.c"
  "${BOOTSTRAP_QBC_C}")
set_target_properties(jsrt_runtime PROPERTIES OUTPUT_NAME jsruntime)
target_include_directories(jsrt_runtime
  PUBLIC
    "$<BUILD_INTERFACE:${RUNTIME_SRC}/include>"
    "$<INSTALL_INTERFACE:include>"
  PRIVATE
    "${RUNTIME_SRC}"
    "${RUNTIME_SRC}/internal")
target_link_libraries(jsrt_runtime PRIVATE jsrt::quickjs jsrt::threadpool
  jsrt::module jsrt::modules_registry)
target_compile_definitions(jsrt_runtime PRIVATE
  "JSRT_RUNTIME_VERSION=\"${PROJECT_VERSION}\"")
jsrt_link_system_libs(jsrt_runtime)
jsrt_c_options(jsrt_runtime)

# JNI headers: NDK sysroot on Android, JDK headers on the host.
include(FindJniHeaders)
if(NOT JSRT_JNI_FOUND)
  message(FATAL_ERROR "JNI headers not found (install a JDK or set JAVA_HOME)")
endif()
target_include_directories(jsrt_runtime PRIVATE ${JSRT_JNI_INCLUDE_DIRS})

if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
  target_compile_options(jsrt_runtime PRIVATE -fvisibility=hidden)
  target_link_options(jsrt_runtime PRIVATE -Wl,--no-undefined)
endif()

# Release size: the shipped Android library must not carry debug symbols.
# Host builds keep them for tests and debugging.
if(RUNTIME_PLATFORM STREQUAL "android" AND JSRT_STRIP_PRODUCTS AND CMAKE_STRIP)
  add_custom_command(TARGET jsrt_runtime POST_BUILD
    COMMAND "${CMAKE_STRIP}" --strip-unneeded "$<TARGET_FILE:jsrt_runtime>"
    COMMENT "Stripping debug symbols from libjsruntime.so")
endif()

jsrt_precompile_depends(jsrt_runtime)

add_library(jsrt::runtime ALIAS jsrt_runtime)
jsrt_stage_headers(jsrt_runtime DEST jsrt HEADERS "${RUNTIME_SRC}/include/jsrt/loop.h")

# Embedding SDK headers: the event loop API plus the platform JNI headers and
# the Node-API headers (the specification requires both to be shipped).
jsrt_stage_headers(jsrt_runtime HEADERS ${JSRT_JNI_HEADERS})

set(NAPI_HEADERS_DIR "${RUNTIME_ROOT_DIR}/3rdParty/node-api-headers/include")
jsrt_fail_if_missing("${NAPI_HEADERS_DIR}/node_api.h"
  "The node-api-headers submodule is missing. Run tools/deps/sync-submodules.sh")
jsrt_stage_headers(jsrt_runtime HEADERS
  "${NAPI_HEADERS_DIR}/node_api.h"
  "${NAPI_HEADERS_DIR}/node_api_types.h"
  "${NAPI_HEADERS_DIR}/js_native_api.h"
  "${NAPI_HEADERS_DIR}/js_native_api_types.h")
