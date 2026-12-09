# Ada URL parser component.
#
# The original ada repository (3rdParty/ada) is amalgamated locally at build
# time with its own singleheader generator. The C++20 amalgamation is compiled
# into a static library for the `url` module.
#
# Products (build/ada/):
#   include/ada.h, include/ada_c.h
#   lib/libada.a
jsrt_component(ada)

set(ADA_SRC "${RUNTIME_ROOT_DIR}/3rdParty/ada")
jsrt_fail_if_missing("${ADA_SRC}/singleheader/amalgamate.py"
  "The ada submodule is missing. Run tools/deps/sync-submodules.sh")

find_package(Python3 COMPONENTS Interpreter REQUIRED)

set(ADA_GEN "${CMAKE_CURRENT_BINARY_DIR}/amalgamation")
set(ADA_CPP "${ADA_GEN}/ada.cpp")
set(ADA_H "${ADA_GEN}/ada.h")
set(ADA_C_H "${ADA_GEN}/ada_c.h")

add_custom_command(
  OUTPUT "${ADA_CPP}" "${ADA_H}" "${ADA_C_H}"
  COMMAND "${CMAKE_COMMAND}" -E make_directory "${ADA_GEN}"
  COMMAND "${CMAKE_COMMAND}" -E env "AMALGAMATE_OUTPUT_PATH=${ADA_GEN}"
          "${Python3_EXECUTABLE}" "${ADA_SRC}/singleheader/amalgamate.py"
  WORKING_DIRECTORY "${ADA_SRC}"
  DEPENDS "${ADA_SRC}/singleheader/amalgamate.py"
  COMMENT "Amalgamating ada from 3rdParty/ada (out of tree)"
  VERBATIM)

add_library(jsrt_ada STATIC "${ADA_CPP}")
set_target_properties(jsrt_ada PROPERTIES OUTPUT_NAME ada)
target_include_directories(jsrt_ada PUBLIC
  "$<BUILD_INTERFACE:${ADA_GEN}>")
target_compile_features(jsrt_ada PRIVATE cxx_std_20)
# Generated third-party code: keep the build quiet.
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  target_compile_options(jsrt_ada PRIVATE -w)
endif()
add_library(jsrt::ada ALIAS jsrt_ada)

jsrt_stage_headers(jsrt_ada HEADERS "${ADA_H}" "${ADA_C_H}")
