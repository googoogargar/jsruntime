# node:net builtin module: POSIX sockets + epoll.
#
# Products (build/net/):
#   lib/libjsrt_net.a
jsrt_component(net)

set(NET_SRC "${RUNTIME_ROOT_DIR}/src/modules/net")
jsrt_precompile_cjs_js(NET_QBC_C jsrt_net_qbc "${NET_SRC}/js/net.js")

add_library(jsrt_net STATIC
  "${NET_SRC}/src/net.c"
  "${NET_QBC_C}")
set_target_properties(jsrt_net PROPERTIES OUTPUT_NAME jsrt_net)
target_include_directories(jsrt_net PUBLIC
  "$<BUILD_INTERFACE:${NET_SRC}>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/modules>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/modules/module>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/runtime>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/runtime/internal>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/runtime/include>")
target_link_libraries(jsrt_net PUBLIC jsrt::module)
jsrt_c_options(jsrt_net)
jsrt_precompile_depends(jsrt_net)

add_library(jsrt::net ALIAS jsrt_net)
