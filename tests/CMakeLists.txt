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

add_executable(jsrt_test_threadpool threadpool/test_threadpool.c)
target_include_directories(jsrt_test_threadpool PRIVATE
  "${RUNTIME_ROOT_DIR}/src/runtime"
  "${RUNTIME_ROOT_DIR}/src/runtime/internal"
  "${RUNTIME_ROOT_DIR}/src/threadpool")
target_link_libraries(jsrt_test_threadpool PRIVATE
  jsrt::runtime
  jsrt::threadpool
  jsrt::quickjs)
jsrt_c_options(jsrt_test_threadpool)

add_test(NAME threadpool.pool COMMAND jsrt_test_threadpool)
set_tests_properties(threadpool.pool PROPERTIES TIMEOUT 30)

add_executable(jsrt_test_ada_sqlite deps/test_ada_sqlite.cpp)
target_link_libraries(jsrt_test_ada_sqlite PRIVATE
  jsrt::ada
  jsrt::sqlite
  Threads::Threads
  ${CMAKE_DL_LIBS}
  m)
jsrt_cxx_options(jsrt_test_ada_sqlite)

add_test(NAME deps.ada_sqlite COMMAND jsrt_test_ada_sqlite)
set_tests_properties(deps.ada_sqlite PROPERTIES TIMEOUT 30)
