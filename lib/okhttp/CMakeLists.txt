# OkHttp single-jar bundle (Java dependency, ABI independent).
#
# Products (build/okhttp/):
#   lib/jsruntime-okhttp.jar   okhttp + okio + kotlin-stdlib + annotations
jsrt_component(okhttp)

set(OKHTTP_JAR "${RUNTIME_ROOT_DIR}/build/okhttp/lib/jsruntime-okhttp.jar")
set(OKHTTP_SCRIPT "${RUNTIME_ROOT_DIR}/tools/java/build-okhttp-jar.sh")

add_custom_command(
  OUTPUT "${OKHTTP_JAR}"
  COMMAND "${CMAKE_COMMAND}" -E make_directory "${RUNTIME_ROOT_DIR}/build/okhttp/lib"
  COMMAND bash "${OKHTTP_SCRIPT}" "${OKHTTP_JAR}"
  DEPENDS "${OKHTTP_SCRIPT}"
  COMMENT "Building the bundled OkHttp jar"
  VERBATIM)

add_custom_target(jsrt_okhttp ALL DEPENDS "${OKHTTP_JAR}")
set(JSRT_OKHTTP_JAR "${OKHTTP_JAR}" CACHE INTERNAL "Bundled OkHttp jar")
