# nghttp2 dependency (vendored HTTP/2 library).
#
# Products (build/nghttp2/):
#   lib/libjsrt_nghttp2.a
jsrt_component(nghttp2)

set(NGHTTP2_SRC "${RUNTIME_ROOT_DIR}/3rdParty/nghttp2")
jsrt_fail_if_missing("${NGHTTP2_SRC}/lib/includes/nghttp2/nghttp2.h"
  "The nghttp2 submodule is missing. Run tools/deps/sync-submodules.sh")

file(GLOB NGHTTP2_SOURCES CONFIGURE_DEPENDS "${NGHTTP2_SRC}/lib/*.c")

# nghttp2ver.h is generated from the template by autotools upstream.
set(NGHTTP2_GEN "${CMAKE_CURRENT_BINARY_DIR}/gen/include/nghttp2")
file(MAKE_DIRECTORY "${NGHTTP2_GEN}")
file(READ "${NGHTTP2_SRC}/lib/includes/nghttp2/nghttp2ver.h.in" NGHTTP2_VER)
string(REPLACE "@PACKAGE_VERSION@" "1.64.0" NGHTTP2_VER "${NGHTTP2_VER}")
string(REPLACE "@PACKAGE_VERSION_NUM@" "0x014000" NGHTTP2_VER "${NGHTTP2_VER}")
file(WRITE "${NGHTTP2_GEN}/nghttp2ver.h" "${NGHTTP2_VER}")

add_library(jsrt_nghttp2 STATIC ${NGHTTP2_SOURCES})
set_target_properties(jsrt_nghttp2 PROPERTIES OUTPUT_NAME jsrt_nghttp2)
target_include_directories(jsrt_nghttp2 PUBLIC
  "$<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}/gen/include>"
  "$<BUILD_INTERFACE:${NGHTTP2_SRC}/lib/includes>"
  "$<BUILD_INTERFACE:${NGHTTP2_SRC}/lib>")
target_compile_definitions(jsrt_nghttp2 PRIVATE
  NGHTTP2_STATICLIB=1
  HAVE_ARPA_INET_H=1
  HAVE_NETINET_IN_H=1
  HAVE_SYS_SOCKET_H=1
  HAVE_UNISTD_H=1
  HAVE_NETDB_H=1
  HAVE_SYS_TIME_H=1
  HAVE_TIME_H=1)
target_compile_options(jsrt_nghttp2 PRIVATE -w)
add_library(jsrt::nghttp2 ALIAS jsrt_nghttp2)
