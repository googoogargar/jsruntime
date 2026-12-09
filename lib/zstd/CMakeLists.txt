# zstd dependency (vendored source under 3rdParty/zstd).
#
# Products (build/zstd/):
#   lib/libjsrt_zstd.a
jsrt_component(zstd)

set(ZSTD_SRC "${RUNTIME_ROOT_DIR}/3rdParty/zstd")
jsrt_fail_if_missing("${ZSTD_SRC}/lib/zstd.h"
  "The zstd submodule is missing. Run tools/deps/sync-submodules.sh")

file(GLOB ZSTD_SOURCES CONFIGURE_DEPENDS
  "${ZSTD_SRC}/lib/common/*.c"
  "${ZSTD_SRC}/lib/compress/*.c"
  "${ZSTD_SRC}/lib/decompress/*.c")

add_library(jsrt_zstd STATIC ${ZSTD_SOURCES})
set_target_properties(jsrt_zstd PROPERTIES OUTPUT_NAME jsrt_zstd)
target_include_directories(jsrt_zstd PUBLIC
  "$<BUILD_INTERFACE:${ZSTD_SRC}/lib>")
# Portable C only: the vendored assembly HUF loops are not part of the source
# set, so disable asm (also keeps host/Android builds identical).
target_compile_definitions(jsrt_zstd PRIVATE ZSTD_DISABLE_ASM)
target_compile_options(jsrt_zstd PRIVATE -w)
add_library(jsrt::zstd ALIAS jsrt_zstd)
