# Native test suite (host builds only; see the top-level CMakeLists.txt).

add_executable(jsrt_test_event_loop runtime/test_event_loop.c)
target_include_directories(jsrt_test_event_loop PRIVATE
  "${RUNTIME_ROOT_DIR}/src/runtime"
  "${RUNTIME_ROOT_DIR}/src/runtime/internal")
target_link_libraries(jsrt_test_event_loop PRIVATE
  jsrt::runtime
  jsrt::quickjs)
jsrt_c_options(jsrt_test_event_loop)

add_test(NAME runtime.event_loop COMMAND jsrt_test_event_loop)
set_tests_properties(runtime.event_loop PROPERTIES TIMEOUT 30)
