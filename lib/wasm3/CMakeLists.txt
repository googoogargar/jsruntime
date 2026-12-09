# wasm3 dependency (vendored interpreter; no JIT).
#
# Products (build/wasm3/):
#   lib/libjsrt_wasm3.a
jsrt_component(wasm3)

set(WASM3_SRC "${RUNTIME_ROOT_DIR}/3rdParty/wasm3")
jsrt_fail_if_missing("${WASM3_SRC}/source/wasm3.h"
  "The wasm3 submodule is missing. Run tools/deps/sync-submodules.sh")

file(GLOB WASM3_SOURCES CONFIGURE_DEPENDS
  "${WASM3_SRC}/source/m3_*.c")
list(FILTER WASM3_SOURCES EXCLUDE REGEX "m3_api_(libc|meta_wasi|tracer|uvwasi|wasi)\\.c$")

add_library(jsrt_wasm3 STATIC ${WASM3_SOURCES})
set_target_properties(jsrt_wasm3 PROPERTIES OUTPUT_NAME jsrt_wasm3)
target_include_directories(jsrt_wasm3 PUBLIC
  "$<BUILD_INTERFACE:${WASM3_SRC}/source>")
target_compile_definitions(jsrt_wasm3 PRIVATE d_m3HasFloat=1)
target_compile_options(jsrt_wasm3 PRIVATE -w)
add_library(jsrt::wasm3 ALIAS jsrt_wasm3)
