# node:fs builtin module: dedicated 8-thread I/O pool + POSIX operations.
#
# Products (build/fs/):
#   lib/libjsrt_fs.a
jsrt_component(fs)

set(FS_SRC "${RUNTIME_ROOT_DIR}/src/modules/fs")
jsrt_precompile_cjs_js(FS_QBC_C jsrt_fs_qbc "${FS_SRC}/js/fs.js")

add_library(jsrt_fs STATIC
  "${FS_SRC}/src/fs.c"
  "${FS_SRC}/src/fs_watch.c"
  "${FS_SRC}/src/fs_pool.c"
  "${FS_QBC_C}")
set_target_properties(jsrt_fs PROPERTIES OUTPUT_NAME jsrt_fs)
target_include_directories(jsrt_fs PUBLIC
  "$<BUILD_INTERFACE:${FS_SRC}>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/modules>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/modules/module>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/runtime>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/runtime/internal>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/runtime/include>")
target_link_libraries(jsrt_fs PUBLIC jsrt::module Threads::Threads)
jsrt_c_options(jsrt_fs)
jsrt_precompile_depends(jsrt_fs)

add_library(jsrt::fs ALIAS jsrt_fs)
