# Java bridge component: the Java class the app uses to drive libruntime.
#
# Products (build/javaruntime/):
#   lib/jsruntime.jar
#
# The jar is platform neutral (plain java.* classes only); it is compiled with
# the host JDK for a Java 8 bytecode target so it can be packaged into Android
# apps and used by the host JNI tests.
jsrt_component(javaruntime)

find_package(Java COMPONENTS Development REQUIRED)

set(JAVA_SRC_ROOT "${RUNTIME_ROOT_DIR}/java/runtime/src/main/java")
file(GLOB_RECURSE JAVA_SOURCES "${JAVA_SRC_ROOT}/*.java")
if(NOT JAVA_SOURCES)
  message(FATAL_ERROR "No Java sources found under ${JAVA_SRC_ROOT}")
endif()

set(JSRT_JAVARUNTIME_JAR "${JSRT_COMPONENT_OUT}/lib/jsruntime.jar")
set(_classes "${CMAKE_CURRENT_BINARY_DIR}/classes")

# HttpBridge compiles against the bundled OkHttp jar (delivered separately).
set(_javac_classpath "")
if(DEFINED JSRT_OKHTTP_JAR)
  # The jar is produced by the okhttp target during the build; it must not
  # exist yet at configure time, so do not test for it here.
  set(_javac_classpath "-cp" "${JSRT_OKHTTP_JAR}")
endif()

add_custom_command(
  OUTPUT "${JSRT_JAVARUNTIME_JAR}"
  COMMAND "${CMAKE_COMMAND}" -E rm -rf "${_classes}"
  COMMAND "${CMAKE_COMMAND}" -E make_directory "${_classes}"
  COMMAND "${CMAKE_COMMAND}" -E make_directory "${JSRT_COMPONENT_OUT}/lib"
  COMMAND "${Java_JAVAC_EXECUTABLE}" --release 8 -Xlint:-options
          ${_javac_classpath}
          -d "${_classes}" ${JAVA_SOURCES}
  COMMAND "${Java_JAR_EXECUTABLE}" --create --file "${JSRT_JAVARUNTIME_JAR}"
          -C "${_classes}" .
  DEPENDS ${JAVA_SOURCES} "${JSRT_OKHTTP_JAR}"
  COMMENT "Building jsruntime.jar"
  VERBATIM)

add_custom_target(jsrt_javaruntime ALL DEPENDS "${JSRT_JAVARUNTIME_JAR}")
if(TARGET jsrt_okhttp)
  add_dependencies(jsrt_javaruntime jsrt_okhttp)
endif()

set(JSRT_JAVARUNTIME_JAR "${JSRT_JAVARUNTIME_JAR}" CACHE INTERNAL
    "Runtime Java bridge jar")
