# RuntimeCommon.cmake — shared helpers for every JSRuntime subproject.
#
# Contract (see docs/build.md):
#   * Sources of a subproject live under src/<name>/ (or 3rdParty/<name>/ for
#     third-party code); its build system lives in lib/<name>/CMakeLists.txt.
#   * Products are written to build/<name>/{bin,include,lib}. When building for
#     Android, an ABI directory is inserted: build/<name>/<abi>/{bin,include,lib}.
#
# A component CMakeLists.txt starts with:
#
#   jsrt_component(<name>)
#
# which configures the output directories inherited by every target defined in
# that directory afterwards.

include_guard(GLOBAL)

if(NOT DEFINED RUNTIME_ROOT_DIR)
  message(FATAL_ERROR "RUNTIME_ROOT_DIR must be defined before including RuntimeCommon.cmake")
endif()

# Directory that holds CMake's object files. Kept separate from the product
# tree so that build/<name> only ever contains installable artifacts.
set(RUNTIME_OBJ_DIR "${CMAKE_BINARY_DIR}/obj" CACHE INTERNAL
    "Object file tree for JSRuntime components")

# jsrt_out_dir(<name> <out_var>)
#
# Compute the product root of a component: build/<name>, or
# build/<name>/<abi> for Android multi-ABI builds. Development-only builds
# (Debug, sanitizers) set RUNTIME_OUTPUT_VARIANT so that they never overwrite
# the products of the default host build.
function(jsrt_out_dir name out_var)
  if(RUNTIME_ABI)
    set(_dir "${RUNTIME_ROOT_DIR}/build/${name}/${RUNTIME_ABI}")
  elseif(RUNTIME_OUTPUT_VARIANT)
    set(_dir "${RUNTIME_ROOT_DIR}/build/${name}/${RUNTIME_OUTPUT_VARIANT}")
  else()
    set(_dir "${RUNTIME_ROOT_DIR}/build/${name}")
  endif()
  set(${out_var} "${_dir}" PARENT_SCOPE)
endfunction()

# jsrt_component(<name>) — must be a macro so the directory-scope variables
# below are visible to targets declared after it in the same CMakeLists.txt.
macro(jsrt_component name)
  if(NOT DEFINED RUNTIME_ROOT_DIR)
    message(FATAL_ERROR "jsrt_component() used before RuntimeCommon.cmake was included")
  endif()
  jsrt_out_dir("${name}" JSRT_COMPONENT_OUT)
  set(JSRT_COMPONENT_NAME "${name}")
  set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${JSRT_COMPONENT_OUT}/lib")
  set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${JSRT_COMPONENT_OUT}/lib")
  set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${JSRT_COMPONENT_OUT}/bin")
endmacro()

# jsrt_add_component(<name>)
#
# Configure lib/<name>/CMakeLists.txt out of tree (build/.cmake/.../obj/<name>).
function(jsrt_add_component name)
  set(_src "${RUNTIME_ROOT_DIR}/lib/${name}")
  if(NOT EXISTS "${_src}/CMakeLists.txt")
    message(FATAL_ERROR "Missing component build system: lib/${name}/CMakeLists.txt")
  endif()
  add_subdirectory("${_src}" "${RUNTIME_OBJ_DIR}/${name}")
endfunction()

# --- JavaScript bytecode precompilation -------------------------------------
#
# qjsc runs on the build host. Host builds create it as part of the build;
# Android builds consume the host-tools preset through QJSC_EXECUTABLE.
set(QJSC_EXECUTABLE "" CACHE FILEPATH
    "Host qjsc used to precompile JavaScript sources (cross builds)")

# jsrt_precompile_js(<out_var> <c_name> <js_file>)
#
# Compile a JavaScript file to QuickJS bytecode embedded in a generated C file.
# Sets <out_var> to that C file. The caller must add the file to a target that
# also depends on the qjsc target (see jsrt_precompile_depends).
function(jsrt_precompile_js out_var c_name js_file)
  if(TARGET jsrt::qjsc)
    set(_qjsc "$<TARGET_FILE:jsrt::qjsc>")
    set(_dep jsrt_qjsc)
  elseif(QJSC_EXECUTABLE)
    set(_qjsc "${QJSC_EXECUTABLE}")
    set(_dep "${QJSC_EXECUTABLE}")
  else()
    message(FATAL_ERROR
      "No JavaScript bytecode compiler available. Build the host-tools preset "
      "or pass -DQJSC_EXECUTABLE=<repo>/build/quickjs/bin/qjsc")
  endif()
  set(_generated "${CMAKE_CURRENT_BINARY_DIR}/gen/${c_name}.c")
  add_custom_command(
    OUTPUT "${_generated}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/gen"
    COMMAND ${_qjsc} -c -N ${c_name} -o "${_generated}" "${js_file}"
    DEPENDS ${_dep} "${js_file}"
    COMMENT "Precompiling ${js_file} to QuickJS bytecode"
    VERBATIM)
  set(${out_var} "${_generated}" PARENT_SCOPE)
endfunction()

# jsrt_precompile_depends(<target>)
# Ensure the target is built after qjsc when qjsc is part of this build.
function(jsrt_precompile_depends target)
  if(TARGET jsrt_qjsc)
    add_dependencies(${target} jsrt_qjsc)
  endif()
endfunction()

# jsrt_stage_headers(<target> [DEST <subdir>] HEADERS <header>...)
#
# Copy public headers of a component into build/<name>/include after the target
# is built, so the product tree always has the standard bin/include/lib layout.
function(jsrt_stage_headers target)
  cmake_parse_arguments(ARG "" "DEST" "HEADERS" ${ARGN})
  if(NOT ARG_HEADERS)
    return()
  endif()
  if(NOT ARG_DEST)
    set(ARG_DEST ".")
  endif()
  set(_dest "${JSRT_COMPONENT_OUT}/include/${ARG_DEST}")
  set(_cmds "")
  foreach(hdr IN LISTS ARG_HEADERS)
    get_filename_component(_fname "${hdr}" NAME)
    list(APPEND _cmds
         COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${hdr}" "${_dest}/${_fname}")
  endforeach()
  add_custom_command(TARGET ${target} POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${_dest}"
    ${_cmds}
    COMMENT "Staging ${ARG_HEADERS} into build/${JSRT_COMPONENT_NAME}/include/${ARG_DEST}")
endfunction()

# jsrt_c_options(<target>) / jsrt_cxx_options(<target>)
#
# House style compiler flags for first-party code. Third-party code is compiled
# with warnings disabled and must not use these.
function(jsrt_c_options target)
  target_compile_features(${target} PRIVATE c_std_11)
  if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(${target} PRIVATE
      -Wall -Wextra -Wshadow -Wstrict-prototypes -Wmissing-prototypes
      -Wno-unused-parameter -Wundef -fno-common)
  endif()
endfunction()

function(jsrt_cxx_options target)
  target_compile_features(${target} PRIVATE cxx_std_20)
  if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(${target} PRIVATE
      -Wall -Wextra -Wshadow -Wno-unused-parameter -Wundef -fno-common)
  endif()
endfunction()

# jsrt_link_system_libs(<target>)
#
# System libraries the runtime is allowed to depend on: pthread and z (see the
# specification). dl/m are required by the engine/host platform plumbing.
function(jsrt_link_system_libs target)
  target_link_libraries(${target} PRIVATE Threads::Threads ${CMAKE_DL_LIBS} m)
  if(RUNTIME_PLATFORM STREQUAL "host")
    find_package(ZLIB REQUIRED)
    target_link_libraries(${target} PRIVATE ZLIB::ZLIB)
  else()
    target_link_libraries(${target} PRIVATE z)
  endif()
endfunction()

# jsrt_fail_if_missing(<path> <hint>)
function(jsrt_fail_if_missing path hint)
  if(NOT EXISTS "${path}")
    message(FATAL_ERROR "Missing ${path}\n${hint}")
  endif()
endfunction()
