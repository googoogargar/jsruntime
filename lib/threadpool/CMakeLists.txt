# General purpose thread pool (2 workers), linked into the runtime library.
#
# Products (build/threadpool/):
#   lib/libjsrt_threadpool.a
#
# The pool has no dependency on the runtime library at link level: it uses the
# public event loop API (jsrt/loop.h), whose symbols are provided by
# libjsruntime.so when the pool is linked into it.
jsrt_component(threadpool)

set(THREADPOOL_SRC "${RUNTIME_ROOT_DIR}/src/threadpool")

add_library(jsrt_threadpool STATIC "${THREADPOOL_SRC}/src/threadpool.c")
set_target_properties(jsrt_threadpool PROPERTIES OUTPUT_NAME jsrt_threadpool)
target_include_directories(jsrt_threadpool PUBLIC
  "$<BUILD_INTERFACE:${THREADPOOL_SRC}>"
  "$<BUILD_INTERFACE:${RUNTIME_ROOT_DIR}/src/runtime/include>")
target_link_libraries(jsrt_threadpool PUBLIC Threads::Threads)
jsrt_c_options(jsrt_threadpool)

# JNI: the pool keeps one JNIEnv per worker. On Android jni.h comes from the
# NDK sysroot; on the host we use the JDK headers when available.
if(RUNTIME_PLATFORM STREQUAL "android")
  set(_threadpool_jni TRUE)
else()
  find_package(JNI QUIET)
  if(JNI_FOUND)
    set(_threadpool_jni TRUE)
  endif()
endif()
if(_threadpool_jni)
  target_compile_definitions(jsrt_threadpool PRIVATE JSRT_HAVE_JNI=1)
  if(JNI_FOUND)
    target_include_directories(jsrt_threadpool PRIVATE ${JNI_INCLUDE_DIRS})
  endif()
endif()

add_library(jsrt::threadpool ALIAS jsrt_threadpool)
