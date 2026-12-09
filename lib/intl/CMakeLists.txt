# node:intl builtin module: Java/ART internationalisation through JNI.
#
# Products (build/intl/):
#   lib/libjsrt_intl.a
jsrt_component(intl)

set(INTL_SRC "${RUNTIME_ROOT_DIR}/src/modules/intl")
jsrt_precompile_cjs_js(INTL_QBC_C jsrt_intl_qbc "${INTL_SRC}/js/intl.js")

add_library(jsrt_intl STATIC
  "${INTL_SRC}/src/intl.c"
  "${INTL_QBC_C}")
set_target_properties(jsrt_intl PROPERTIES OUTPUT_NAME jsrt_intl)
target_include_directories(jsrt_intl PUBLIC
  "$<BUILD_INTERFACE:${INTL_SRC}>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/modules>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/modules/module>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/runtime>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/runtime/internal>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/runtime/include>")
target_link_libraries(jsrt_intl PUBLIC jsrt::module)
include(FindJniHeaders)
if(JSRT_JNI_FOUND)
  target_include_directories(jsrt_intl PRIVATE ${JSRT_JNI_INCLUDE_DIRS})
endif()
jsrt_c_options(jsrt_intl)
jsrt_precompile_depends(jsrt_intl)

add_library(jsrt::intl ALIAS jsrt_intl)
