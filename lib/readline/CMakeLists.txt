# node:readline + node:readline/promises builtin modules.
#
# Products (build/readline/):
#   lib/libjsrt_readline.a
jsrt_component(readline)

set(READLINE_SRC "${RUNTIME_ROOT_DIR}/src/modules/readline")
jsrt_fail_if_missing("${READLINE_SRC}/js/readline.js"
  "Builtin module sources for 'readline' are missing")
jsrt_precompile_cjs_js(READLINE_QBC_C jsrt_readline_qbc
  "${READLINE_SRC}/js/readline.js")
jsrt_precompile_cjs_js(READLINE_PROMISES_QBC_C jsrt_readline_promises_qbc
  "${READLINE_SRC}/js/readline_promises.js")

add_library(jsrt_readline STATIC
  "${READLINE_SRC}/src/readline.c"
  ${READLINE_QBC_C}
  ${READLINE_PROMISES_QBC_C})
set_target_properties(jsrt_readline PROPERTIES OUTPUT_NAME jsrt_readline)
target_include_directories(jsrt_readline PUBLIC
  "$<BUILD_INTERFACE:${READLINE_SRC}>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/modules>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/modules/module>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/runtime>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/runtime/internal>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/runtime/include>")
target_link_libraries(jsrt_readline PUBLIC jsrt::module)
jsrt_c_options(jsrt_readline)
jsrt_precompile_depends(jsrt_readline)

add_library(jsrt::readline ALIAS jsrt_readline)
