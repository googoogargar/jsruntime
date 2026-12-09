# brotli dependency (vendored source under 3rdParty/brotli).
#
# Products (build/brotli/):
#   lib/libjsrt_brotli.a
jsrt_component(brotli)

set(BROTLI_SRC "${RUNTIME_ROOT_DIR}/3rdParty/brotli")
jsrt_fail_if_missing("${BROTLI_SRC}/c/include/brotli/encode.h"
  "The brotli submodule is missing. Run tools/deps/sync-submodules.sh")

file(GLOB BROTLI_SOURCES CONFIGURE_DEPENDS
  "${BROTLI_SRC}/c/common/*.c"
  "${BROTLI_SRC}/c/enc/*.c"
  "${BROTLI_SRC}/c/dec/*.c")

add_library(jsrt_brotli STATIC ${BROTLI_SOURCES})
set_target_properties(jsrt_brotli PROPERTIES OUTPUT_NAME jsrt_brotli)
target_include_directories(jsrt_brotli PUBLIC
  "$<BUILD_INTERFACE:${BROTLI_SRC}/c/include>")
target_compile_options(jsrt_brotli PRIVATE -w)
add_library(jsrt::brotli ALIAS jsrt_brotli)
