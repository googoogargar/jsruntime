# PrecompileCjs.cmake — build a CommonJS-wrapped bytecode file.
#
# Invoked with -P from jsrt_precompile_cjs_js(). Reads the wrapper prefix, the
# module source and the wrapper suffix, concatenates them, and runs qjsc so the
# generated C array contains a function expression the module system can call
# with (exports, require, module, __filename, __dirname).
#
# Required variables: QJSC, C_NAME, SOURCE_FILE, PREFIX_FILE, SUFFIX_FILE,
#                     WRAPPED_FILE, OUTPUT_FILE

foreach(required QJSC C_NAME SOURCE_FILE PREFIX_FILE SUFFIX_FILE WRAPPED_FILE OUTPUT_FILE)
  if(NOT DEFINED ${required})
    message(FATAL_ERROR "PrecompileCjs.cmake: missing ${required}")
  endif()
endforeach()

file(READ "${PREFIX_FILE}" _prefix)
file(READ "${SOURCE_FILE}" _source)
file(READ "${SUFFIX_FILE}" _suffix)
file(WRITE "${WRAPPED_FILE}" "${_prefix}${_source}${_suffix}")

# Compile through a relative filename so bytecode stack frames do not leak the
# absolute build directory of the machine that produced the artifact.
get_filename_component(_wrapped_dir "${WRAPPED_FILE}" DIRECTORY)
get_filename_component(_wrapped_name "${WRAPPED_FILE}" NAME)
execute_process(
  COMMAND "${QJSC}" -c -N "${C_NAME}" -o "${OUTPUT_FILE}" "${_wrapped_name}"
  WORKING_DIRECTORY "${_wrapped_dir}"
  RESULT_VARIABLE _result)
if(NOT _result EQUAL 0)
  message(FATAL_ERROR "qjsc failed for ${SOURCE_FILE} (exit ${_result})")
endif()
