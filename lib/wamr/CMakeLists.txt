# WAMR dependency (classic interpreter, reference types, no JIT/AOT).
#
# Products (build/wamr/):
#   lib/libjsrt_wamr.a
jsrt_component(wamr)

set(WAMR_SRC "${RUNTIME_ROOT_DIR}/3rdParty/wamr")
jsrt_fail_if_missing("${WAMR_SRC}/core/iwasm/include/wasm_export.h"
  "The WAMR submodule is missing. Run tools/deps/sync-submodules.sh")

set(WAMR_ROOT_DIR "${WAMR_SRC}")
set(WAMR_BUILD_PLATFORM "linux")
set(WAMR_BUILD_TARGET "X86_64")
if(RUNTIME_ABI STREQUAL "arm64-v8a")
  set(WAMR_BUILD_PLATFORM "android")
  set(WAMR_BUILD_TARGET "AARCH64")
elseif(RUNTIME_ABI STREQUAL "x86_64")
  set(WAMR_BUILD_PLATFORM "android")
  set(WAMR_BUILD_TARGET "X86_64")
endif()

# Minimal interpreter only. Reference types are required for wasm-bindgen's
# externref host bindings; WASI/libc, threads, AOT and all JIT modes are off.
set(WAMR_BUILD_INTERP 1)
set(WAMR_BUILD_FAST_INTERP 0)
set(WAMR_BUILD_AOT 0)
set(WAMR_BUILD_JIT 0)
set(WAMR_BUILD_FAST_JIT 0)
set(WAMR_BUILD_REF_TYPES 1)
set(WAMR_BUILD_GC 0)
set(WAMR_BUILD_STRINGREF 0)
set(WAMR_BUILD_SIMD 0)
set(WAMR_BUILD_BULK_MEMORY 1)
set(WAMR_BUILD_MULTI_MODULE 0)
set(WAMR_BUILD_SHARED_MEMORY 0)
set(WAMR_BUILD_THREAD_MGR 0)
set(WAMR_BUILD_LIB_PTHREAD 0)
set(WAMR_BUILD_LIB_WASI_THREADS 0)
set(WAMR_BUILD_LIBC_BUILTIN 0)
set(WAMR_BUILD_LIBC_WASI 0)
set(WAMR_BUILD_LIBC_UVWASI 0)
set(WAMR_BUILD_WASI_NN 0)
set(WAMR_BUILD_WASM_CACHE 0)
set(WAMR_BUILD_DEBUG_INTERP 0)
set(WAMR_BUILD_DEBUG_AOT 0)
set(WAMR_BUILD_DUMP_CALL_STACK 0)
set(WAMR_BUILD_MEMORY_PROFILING 0)
set(WAMR_BUILD_PERF_PROFILING 0)
set(WAMR_BUILD_INVOKE_NATIVE_GENERAL 0)
set(WAMR_DISABLE_APP_ENTRY 1)
set(WAMR_DISABLE_HW_BOUND_CHECK 1)
set(WAMR_DISABLE_STACK_HW_BOUND_CHECK 1)
set(WAMR_BUILD_SANITIZER "")

set(CMAKE_C_STANDARD 99)
include("${WAMR_SRC}/build-scripts/runtime_lib.cmake")

# Build-time patch: WAMR's conservative native-stack guard misfires under
# ASan/UBSan and inside JS host callbacks. Keep the interpreter's software
# bounds checks, but disable only the native-stack-overflow heuristic.
set(WAMR_PATCH_DIR "${CMAKE_CURRENT_BINARY_DIR}/patched")
file(MAKE_DIRECTORY "${WAMR_PATCH_DIR}")
file(READ "${WAMR_SRC}/core/iwasm/common/wasm_runtime_common.c" _wamr_common_src)
string(REPLACE "if ((uint8 *)&boundary < boundary) {" "if (false) {"
  _wamr_common_src "${_wamr_common_src}")
file(WRITE "${WAMR_PATCH_DIR}/wasm_runtime_common.c" "${_wamr_common_src}")
list(REMOVE_ITEM WAMR_RUNTIME_LIB_SOURCE
  "${WAMR_SRC}/core/iwasm/common/wasm_runtime_common.c")
list(APPEND WAMR_RUNTIME_LIB_SOURCE
  "${WAMR_PATCH_DIR}/wasm_runtime_common.c")

file(READ "${WAMR_SRC}/core/iwasm/common/wasm_memory.c" _wamr_memory_src)
string(REPLACE "#include \"wasm_memory.h\""
  "#include \"wasm_memory.h\"\nextern void jsrt_wasm_memory_grew(void *module_inst, void *memory_inst);"
  _wamr_memory_src "${_wamr_memory_src}")
string(REPLACE "    memory->cur_page_count = total_page_count;"
  "    memory->cur_page_count = total_page_count;\n    jsrt_wasm_memory_grew((void *)module, (void *)memory);"
  _wamr_memory_src "${_wamr_memory_src}")
file(WRITE "${WAMR_PATCH_DIR}/wasm_memory.c" "${_wamr_memory_src}")
list(REMOVE_ITEM WAMR_RUNTIME_LIB_SOURCE
  "${WAMR_SRC}/core/iwasm/common/wasm_memory.c")
list(APPEND WAMR_RUNTIME_LIB_SOURCE
  "${WAMR_PATCH_DIR}/wasm_memory.c")

add_library(jsrt_wamr STATIC ${WAMR_RUNTIME_LIB_SOURCE})
set_target_properties(jsrt_wamr PROPERTIES OUTPUT_NAME jsrt_wamr)
target_include_directories(jsrt_wamr PUBLIC
  "$<BUILD_INTERFACE:${WAMR_SRC}/core/iwasm/include>")
target_compile_options(jsrt_wamr PRIVATE -w )
if(RUNTIME_PLATFORM STREQUAL "android")
  target_link_libraries(jsrt_wamr INTERFACE log)
endif()
jsrt_stage_headers(jsrt_wamr
  HEADERS
    "${WAMR_SRC}/core/iwasm/include/wasm_export.h"
    "${WAMR_SRC}/core/iwasm/include/wasm_c_api.h"
    "${WAMR_SRC}/core/iwasm/include/lib_export.h")
add_library(jsrt::wamr ALIAS jsrt_wamr)
