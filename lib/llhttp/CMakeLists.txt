# llhttp component: HTTP/1.1 parser used by the http server side.
#
# Products (build/llhttp/):
#   include/llhttp.h
#   lib/libllhttp.a
jsrt_component(llhttp)

set(LLHTTP_SRC "${RUNTIME_ROOT_DIR}/3rdParty/llhttp")
jsrt_fail_if_missing("${LLHTTP_SRC}/src/llhttp.c"
  "The llhttp submodule is missing. Run tools/deps/sync-submodules.sh")

add_library(jsrt_llhttp STATIC
  "${LLHTTP_SRC}/src/llhttp.c"
  "${LLHTTP_SRC}/src/http.c"
  "${LLHTTP_SRC}/src/api.c")
set_target_properties(jsrt_llhttp PROPERTIES OUTPUT_NAME llhttp)
target_include_directories(jsrt_llhttp PUBLIC
  "$<BUILD_INTERFACE:${LLHTTP_SRC}/include>")
target_compile_definitions(jsrt_llhttp PRIVATE _GNU_SOURCE)
# Generated third-party parser code.
target_compile_options(jsrt_llhttp PRIVATE -w)
add_library(jsrt::llhttp ALIAS jsrt_llhttp)

jsrt_stage_headers(jsrt_llhttp HEADERS "${LLHTTP_SRC}/include/llhttp.h")
