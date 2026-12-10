# Android NDK toolchain for JSRuntime.
#
# Usage:
#   cmake -S . -B build/.cmake/android-arm64 \
#         -DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/android.cmake \
#         -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-26
#
# The NDK is located through (in order): ANDROID_NDK_ROOT,
# the ANDROID_NDK_ROOT environment variable, $ANDROID_NDK_HOME, or the newest
# NDK installed under $ANDROID_SDK_ROOT/ndk.

if(NOT ANDROID_NDK_ROOT)
  if(DEFINED ENV{ANDROID_NDK_ROOT})
    set(ANDROID_NDK_ROOT "$ENV{ANDROID_NDK_ROOT}")
  elseif(DEFINED ENV{ANDROID_NDK_HOME})
    set(ANDROID_NDK_ROOT "$ENV{ANDROID_NDK_HOME}")
  elseif(DEFINED ENV{ANDROID_SDK_ROOT} AND IS_DIRECTORY "$ENV{ANDROID_SDK_ROOT}/ndk")
    file(GLOB _ndk_dirs LIST_DIRECTORIES true "$ENV{ANDROID_SDK_ROOT}/ndk/*")
    if(_ndk_dirs)
      list(SORT _ndk_dirs COMPARE NATURAL ORDER DESCENDING)
      list(GET _ndk_dirs 0 ANDROID_NDK_ROOT)
    endif()
  endif()
endif()

if(NOT ANDROID_NDK_ROOT OR NOT EXISTS "${ANDROID_NDK_ROOT}/build/cmake/android.toolchain.cmake")
  message(FATAL_ERROR
    "Android NDK not found. Set ANDROID_NDK_ROOT (or ANDROID_NDK_HOME, or install an "
    "NDK under \$ANDROID_SDK_ROOT/ndk). Looked for "
    "\"${ANDROID_NDK_ROOT}/build/cmake/android.toolchain.cmake\".")
endif()

message(STATUS "JSRuntime: using Android NDK at ${ANDROID_NDK_ROOT}")

# Defaults for a modern Android target. API 26 keeps the runtime usable on the
# overwhelming majority of current devices while providing a complete POSIX
# surface (epoll, eventfd, pthreads).
set(ANDROID_ABI "arm64-v8a" CACHE STRING "Android ABI")
set(ANDROID_PLATFORM "android-26" CACHE STRING "Android API level")
# Static libc++: the deliverable is a single self-contained runtime .so.
set(ANDROID_STL "c++_static" CACHE STRING "Android STL")

include("${ANDROID_NDK_ROOT}/build/cmake/android.toolchain.cmake")

# Size-first optimisation for shipped Android artifacts (still stripped by the
# runtime component). Host presets keep their RelWithDebInfo -O2 flags.
if(CMAKE_BUILD_TYPE STREQUAL "RelWithDebInfo")
  set(CMAKE_C_FLAGS_RELWITHDEBINFO "-Os -g -DNDEBUG -fno-unwind-tables -fno-asynchronous-unwind-tables" CACHE STRING "" FORCE)
  set(CMAKE_CXX_FLAGS_RELWITHDEBINFO "-Os -g -DNDEBUG -fno-unwind-tables -fno-asynchronous-unwind-tables" CACHE STRING "" FORCE)
endif()
