# FindJniHeaders.cmake — locate the JNI headers for the target.
#
# CMake's FindJNI insists on AWT/JVM libraries, which we neither need nor link.
# We only need jni.h (plus jni_md.h on host JDKs), so this module derives the
# JDK include directory from javac and reports a header list.
#
# Result variables:
#   JSRT_JNI_INCLUDE_DIRS  include directories to compile against
#   JSRT_JNI_HEADERS       absolute paths of jni.h (+ jni_md.h on hosts)
#   JSRT_JNI_FOUND         TRUE when headers were located
#
# On Android the NDK sysroot provides a self-contained jni.h.


set(JSRT_JNI_FOUND FALSE)
set(JSRT_JNI_INCLUDE_DIRS "")
set(JSRT_JNI_HEADERS "")

if(RUNTIME_PLATFORM STREQUAL "android")
  find_path(JSRT_JNI_INCLUDE_DIR jni.h)
  if(JSRT_JNI_INCLUDE_DIR)
    set(JSRT_JNI_HEADERS "${JSRT_JNI_INCLUDE_DIR}/jni.h")
    set(JSRT_JNI_INCLUDE_DIRS "${JSRT_JNI_INCLUDE_DIR}")
    set(JSRT_JNI_FOUND TRUE)
  endif()
else()
  find_package(Java COMPONENTS Development Runtime QUIET)
  set(_java_home "")
  if(Java_JAVA_EXECUTABLE)
    execute_process(
      COMMAND "${Java_JAVA_EXECUTABLE}" -XshowSettings:properties -version
      ERROR_VARIABLE _java_properties
      OUTPUT_QUIET
      RESULT_VARIABLE _java_result)
    if(_java_result EQUAL 0 AND
       _java_properties MATCHES "java.home = ([^\r\n]+)")
      set(_java_home "${CMAKE_MATCH_1}")
    endif()
  endif()
  # Fallback: <java.home>/bin/javac
  if(NOT _java_home AND Java_JAVAC_EXECUTABLE)
    get_filename_component(_javac_bin "${Java_JAVAC_EXECUTABLE}" DIRECTORY)
    get_filename_component(_java_home "${_javac_bin}" DIRECTORY)
  endif()
  if(NOT _java_home AND DEFINED ENV{JAVA_HOME})
    set(_java_home "$ENV{JAVA_HOME}")
  endif()

  if(_java_home AND EXISTS "${_java_home}/include/jni.h")
    set(JSRT_JNI_INCLUDE_DIRS "${_java_home}/include")
    set(JSRT_JNI_HEADERS "${_java_home}/include/jni.h")
    file(GLOB _jni_md "${_java_home}/include/*/jni_md.h")
    if(_jni_md)
      list(GET _jni_md 0 _jni_md_header)
      get_filename_component(_jni_md_dir "${_jni_md_header}" DIRECTORY)
      list(APPEND JSRT_JNI_INCLUDE_DIRS "${_jni_md_dir}")
      list(APPEND JSRT_JNI_HEADERS "${_jni_md_header}")
    endif()
    set(JSRT_JNI_FOUND TRUE)
  endif()
endif()

if(JSRT_JNI_FOUND)
  message(STATUS "JNI headers: ${JSRT_JNI_HEADERS}")
else()
  message(STATUS "JNI headers not found")
endif()
