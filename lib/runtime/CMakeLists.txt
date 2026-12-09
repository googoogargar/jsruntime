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
# qjsc must run on the build host. Host builds create it as part of this build;
# Android builds consume build/quickjs/bin/qjsc from the host-tools preset.
set(QJSC_EXECUTABLE "" CACHE FILEPATH
    "Host qjsc used to precompile JavaScript sources (cross builds)")

if(TARGET jsrt::qjsc)
  set(_qjsc "$<TARGET_FILE:jsrt::qjsc>")
  set(_qjsc_target jsrt_qjsc)
elseif(QJSC_EXECUTABLE)
  set(_qjsc "${QJSC_EXECUTABLE}")
  set(_qjsc_target "")
  if(NOT EXISTS "${QJSC_EXECUTABLE}")
    message(FATAL_ERROR "QJSC_EXECUTABLE does not exist: ${QJSC_EXECUTABLE}")
  endif()
else()
  message(FATAL_ERROR
    "No JavaScript bytecode compiler available. For cross builds, first run "
    "`tools/build.sh host-tools` and pass -DQJSC_EXECUTABLE=<repo>/build/quickjs/bin/qjsc")
endif()

set(BOOTSTRAP_JS "${RUNTIME_SRC}/js/bootstrap.js")
set(BOOTSTRAP_QBC_C "${RUNTIME_GEN}/bootstrap_qbc.c")

set(_qbc_deps "${BOOTSTRAP_JS}")
if(_qjsc_target)
  list(APPEND _qbc_deps "${_qjsc_target}")
else()
  list(APPEND _qbc_deps "${_qjsc}")
endif()

add_custom_command(
  OUTPUT "${BOOTSTRAP_QBC_C}"
  COMMAND "${CMAKE_COMMAND}" -E make_directory "${RUNTIME_GEN}"
  COMMAND ${_qjsc} -c -N jsrt_bootstrap -o "${BOOTSTRAP_QBC_C}" "${BOOTSTRAP_JS}"
  DEPENDS ${_qbc_deps}
  COMMENT "Precompiling bootstrap.js to QuickJS bytecode"
  VERBATIM)

# --- Library ----------------------------------------------------------------
add_library(jsrt_runtime SHARED
  "${RUNTIME_SRC}/src/loop.c"
  "${RUNTIME_SRC}/src/context.c"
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
target_link_libraries(jsrt_runtime PRIVATE jsrt::quickjs jsrt::threadpool)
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

if(_qjsc_target)
  add_dependencies(jsrt_runtime ${_qjsc_target})
endif()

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
