# node:dns builtin module: POSIX resolver on the general 2-thread pool.
#
# Products (build/dns/):
#   lib/libjsrt_dns.a
jsrt_component(dns)

set(DNS_SRC "${RUNTIME_ROOT_DIR}/src/modules/dns")
jsrt_precompile_cjs_js(DNS_QBC_C jsrt_dns_qbc "${DNS_SRC}/js/dns.js")

add_library(jsrt_dns STATIC
  "${DNS_SRC}/src/dns.c"
  "${DNS_QBC_C}")
set_target_properties(jsrt_dns PROPERTIES OUTPUT_NAME jsrt_dns)
target_include_directories(jsrt_dns PUBLIC
  "$<BUILD_INTERFACE:${DNS_SRC}>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/modules>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/modules/module>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/runtime>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/runtime/internal>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/runtime/include>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/threadpool>")
target_link_libraries(jsrt_dns PUBLIC jsrt::module)
jsrt_c_options(jsrt_dns)
jsrt_precompile_depends(jsrt_dns)

add_library(jsrt::dns ALIAS jsrt_dns)
