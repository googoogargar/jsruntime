# node:crypto builtin module: JCA-backed primitives through JNI.
#
# Products (build/crypto/):
#   lib/libjsrt_crypto.a
jsrt_component(crypto)

set(CRYPTO_SRC "${RUNTIME_ROOT_DIR}/src/modules/crypto")
jsrt_precompile_cjs_js(CRYPTO_QBC_C jsrt_crypto_qbc "${CRYPTO_SRC}/js/crypto.js")

add_library(jsrt_crypto STATIC
  "${CRYPTO_SRC}/src/crypto.c"
  "${CRYPTO_QBC_C}")
set_target_properties(jsrt_crypto PROPERTIES OUTPUT_NAME jsrt_crypto)
target_include_directories(jsrt_crypto PUBLIC
  "$<BUILD_INTERFACE:${CRYPTO_SRC}>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/modules>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/modules/module>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/runtime>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/runtime/internal>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/runtime/include>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/threadpool>")
target_link_libraries(jsrt_crypto PUBLIC jsrt::module)
jsrt_c_options(jsrt_crypto)
jsrt_precompile_depends(jsrt_crypto)

include(FindJniHeaders)
if(JSRT_JNI_FOUND)
  target_include_directories(jsrt_crypto PRIVATE ${JSRT_JNI_INCLUDE_DIRS})
endif()

add_library(jsrt::crypto ALIAS jsrt_crypto)
