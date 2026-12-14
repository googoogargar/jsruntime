cmake_minimum_required(VERSION 3.25)

project(JSRuntime VERSION 0.1.0 LANGUAGES C CXX ASM)

# ---------------------------------------------------------------------------
# Repository-wide configuration
# ---------------------------------------------------------------------------
set(RUNTIME_ROOT_DIR "${CMAKE_CURRENT_SOURCE_DIR}" CACHE INTERNAL "Repository root")
list(APPEND CMAKE_MODULE_PATH "${RUNTIME_ROOT_DIR}/cmake")
include(RuntimeCommon)

if(DEFINED ANDROID_ABI AND NOT ANDROID_ABI STREQUAL "")
  set(RUNTIME_PLATFORM "android")
  set(RUNTIME_ABI "${ANDROID_ABI}")
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  set(RUNTIME_PLATFORM "host")
  set(RUNTIME_ABI "")
else()
  message(FATAL_ERROR
    "Unsupported target platform '${CMAKE_SYSTEM_NAME}'. JSRuntime targets Android "
    "(use cmake/toolchains/android.cmake) and Linux hosts (for tests).")
endif()

set(RUNTIME_OUTPUT_VARIANT "" CACHE STRING
    "Optional product-path variant, e.g. 'debug' or 'asan' (dev presets only)")

if(RUNTIME_ABI)
  message(STATUS "JSRuntime ${PROJECT_VERSION}: platform=${RUNTIME_PLATFORM} abi=${RUNTIME_ABI}")
elseif(RUNTIME_OUTPUT_VARIANT)
  message(STATUS "JSRuntime ${PROJECT_VERSION}: platform=${RUNTIME_PLATFORM} variant=${RUNTIME_OUTPUT_VARIANT}")
else()
  message(STATUS "JSRuntime ${PROJECT_VERSION}: platform=${RUNTIME_PLATFORM}")
endif()

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "Build type" FORCE)
endif()

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS ON)          # epoll/kqueue POSIX APIs need _GNU_SOURCE
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

option(JSRT_BUILD_TESTS "Build the native test suite (host only)" ON)
option(JSRT_BUILD_HOST_TOOLS "Only build host-side tools (e.g. qjsc)" OFF)
option(JSRT_WARNINGS_AS_ERRORS "Treat first-party compiler warnings as errors" OFF)
option(JSRT_STRIP_PRODUCTS
  "Strip debug symbols from released Android shared libraries" ON)

find_package(Threads REQUIRED)

# ---------------------------------------------------------------------------
# Components. Every entry has its sources under src/<name> (or 3rdParty/) and
# its build system under lib/<name>.
# ---------------------------------------------------------------------------
# Builtin Node modules installed into every runtime context, in this order.
# Entries are "<component>|<node specifier without the node: prefix>"; the
# specifier may contain slashes while the component path does not.
set(JSRT_BUILTIN_MODULES
    events|events
    constants|constants
    cluster|cluster
    path|path
    timers|timers
    process|process
    buffer|buffer
    assert|assert
    string_decoder|string_decoder
    querystring|querystring
    punycode|punycode
    util|util
    url|url
    console|console
    os|os
    domain|domain
    stream|stream
    stream_promises|stream/promises
    stream_consumers|stream/consumers
    stream_iter|stream/iter
    stream_web|stream/web
    vm|vm
    fs|fs
    fs_promises|fs/promises
    dns|dns
    net|net
    dgram|dgram
    http|http
    crypto|crypto
    webcrypto|webcrypto
    https|https
    worker_threads|worker_threads
    diagnostic_channel|diagnostic_channel
    inspector|inspector
    perf_hooks|perf_hooks
    v8|v8
    global|global
    readline|readline
    readline_promises|readline/promises
    tty|tty
    intl|intl
    temporal|temporal
    acorn|acorn
    minimatch|minimatch
    sqlite_module|sqlite
    zlib|zlib
    zlib_iter|zlib/iter
    wasm|wasm
    child_process|child_process
    napi|napi
    async_hooks|async_hooks
    async_context|async_context
    tls|tls
    acorn_typescript|acorn_typescript
    module_transform|module_transform
    http2|http2)

jsrt_add_component(quickjs)
jsrt_add_component(llhttp)
jsrt_add_component(npm)
jsrt_add_component(zstd)
jsrt_add_component(brotli)
jsrt_add_component(wasm3)
jsrt_add_component(nghttp2)
jsrt_add_component(okhttp)
jsrt_add_component(sqlite)
jsrt_add_component(ada)

if(NOT JSRT_BUILD_HOST_TOOLS)
  jsrt_add_component(threadpool)
  jsrt_add_component(module)
  foreach(entry IN LISTS JSRT_BUILTIN_MODULES)
    string(REPLACE "|" ";" _parts "${entry}")
    list(GET _parts 0 _component)
    jsrt_add_component(${_component})
  endforeach()
  jsrt_add_component(modules_registry)
  jsrt_add_component(runtime)
  jsrt_add_component(javaruntime)
endif()

# ---------------------------------------------------------------------------
# Tests
# ---------------------------------------------------------------------------
if(JSRT_BUILD_TESTS AND NOT JSRT_BUILD_HOST_TOOLS AND RUNTIME_PLATFORM STREQUAL "host")
  enable_testing()
  add_subdirectory(tests)
endif()
