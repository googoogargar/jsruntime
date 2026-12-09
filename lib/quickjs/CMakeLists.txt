# QuickJS engine component.
#
# Products (build/quickjs/):
#   include/quickjs.h, include/quickjs-libc.h
#   lib/libquickjs.a          engine (quickjs.c, cutils, dtoa, libregexp, libunicode)
#   lib/libquickjs-libc.a     optional helpers (quickjs-libc.c)
#   bin/qjsc                  bytecode compiler (host builds only)
#
# Intl and Temporal data are deliberately NOT bundled: the engine is compiled
# without CONFIG_TEMPORAL_INTL, therefore intl/*.c, temporal/*.c,
# locale-data.c and tzdata_generated.c are excluded, while the Libregexp and
# Libunicode data files stay in (they are part of the core engine).
jsrt_component(quickjs)

set(QJS_SRC "${RUNTIME_ROOT_DIR}/3rdParty/quickjs")
jsrt_fail_if_missing("${QJS_SRC}/quickjs.c"
  "The QuickJS submodule is missing. Run tools/deps/sync-submodules.sh")

file(STRINGS "${QJS_SRC}/VERSION" QJS_VERSION LIMIT_COUNT 1)
if(NOT QJS_VERSION)
  set(QJS_VERSION "unknown")
endif()

add_library(jsrt_quickjs STATIC
  "${QJS_SRC}/quickjs.c"
  "${QJS_SRC}/cutils.c"
  "${QJS_SRC}/dtoa.c"
  "${QJS_SRC}/libregexp.c"
  "${QJS_SRC}/libunicode.c")
set_target_properties(jsrt_quickjs PROPERTIES OUTPUT_NAME quickjs)
# Usage requirements of the engine: consumers must link these *after* the
# archive, which target-level dependencies guarantee.
target_link_libraries(jsrt_quickjs PUBLIC Threads::Threads ${CMAKE_DL_LIBS} m)
target_include_directories(jsrt_quickjs PUBLIC
  "$<BUILD_INTERFACE:${QJS_SRC}>"
  "$<INSTALL_INTERFACE:include>")
target_compile_definitions(jsrt_quickjs PRIVATE
  _GNU_SOURCE
  "CONFIG_VERSION=\"${QJS_VERSION}\"")
# Third-party code: keep the build quiet and avoid imposing our warning policy.
target_compile_options(jsrt_quickjs PRIVATE -w)
add_library(jsrt::quickjs ALIAS jsrt_quickjs)
jsrt_stage_headers(jsrt_quickjs HEADERS
  "${QJS_SRC}/quickjs.h"
  "${QJS_SRC}/quickjs-atom.h"
  "${QJS_SRC}/quickjs-opcode.h")

# quickjs-libc provides the standard helpers (std/os modules, module loader
# glue). It is not required by the runtime core, which owns its own event loop.
add_library(jsrt_quickjs_libc STATIC "${QJS_SRC}/quickjs-libc.c")
set_target_properties(jsrt_quickjs_libc PROPERTIES OUTPUT_NAME quickjs-libc)
target_link_libraries(jsrt_quickjs_libc PUBLIC jsrt::quickjs)
target_compile_definitions(jsrt_quickjs_libc PRIVATE
  _GNU_SOURCE
  "CONFIG_VERSION=\"${QJS_VERSION}\"")
target_compile_options(jsrt_quickjs_libc PRIVATE -w)
add_library(jsrt::quickjs_libc ALIAS jsrt_quickjs_libc)
jsrt_stage_headers(jsrt_quickjs_libc HEADERS "${QJS_SRC}/quickjs-libc.h")

# Host-side bytecode compiler. Cross builds do not run target binaries, so
# Android builds provide QJSC_EXECUTABLE from the host-tools preset instead.
if(RUNTIME_PLATFORM STREQUAL "host")
  add_executable(jsrt_qjsc "${QJS_SRC}/qjsc.c")
  set_target_properties(jsrt_qjsc PROPERTIES OUTPUT_NAME qjsc)
  target_link_libraries(jsrt_qjsc PRIVATE jsrt::quickjs_libc)
  target_compile_definitions(jsrt_qjsc PRIVATE "CONFIG_VERSION=\"${QJS_VERSION}\"")
  target_compile_options(jsrt_qjsc PRIVATE -w)
  add_executable(jsrt::qjsc ALIAS jsrt_qjsc)
endif()
