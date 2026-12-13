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

add_executable(jsrt_test_shadowrealm runtime/test_shadowrealm.c)
target_include_directories(jsrt_test_shadowrealm PRIVATE
  "${RUNTIME_ROOT_DIR}/src/runtime"
  "${RUNTIME_ROOT_DIR}/src/runtime/internal")
target_link_libraries(jsrt_test_shadowrealm PRIVATE jsrt::runtime jsrt::quickjs)
jsrt_c_options(jsrt_test_shadowrealm)

add_test(NAME runtime.shadowrealm COMMAND jsrt_test_shadowrealm)
set_tests_properties(runtime.shadowrealm PROPERTIES TIMEOUT 60)

add_executable(jsrt_test_module module/test_module.c)
target_include_directories(jsrt_test_module PRIVATE
  "${RUNTIME_ROOT_DIR}/src/runtime"
  "${RUNTIME_ROOT_DIR}/src/runtime/internal"
  "${RUNTIME_ROOT_DIR}/src/modules/module")
target_link_libraries(jsrt_test_module PRIVATE jsrt::runtime jsrt::quickjs)
jsrt_c_options(jsrt_test_module)

add_test(NAME module.loader COMMAND jsrt_test_module)
set_tests_properties(module.loader PROPERTIES TIMEOUT 60)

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

# --- JNI smoke test (host only) --------------------------------------------
find_package(Java COMPONENTS Runtime Development REQUIRED)

set(JVM_TEST_SRC "${RUNTIME_ROOT_DIR}/tests/jvm/src/dev/jsruntime/JniSmoke.java")
set(JVM_TEST_CLASSES "${CMAKE_CURRENT_BINARY_DIR}/jvm-classes")
set(JVM_TEST_CLASS "${JVM_TEST_CLASSES}/dev/jsruntime/JniSmoke.class")

add_custom_command(
  OUTPUT "${JVM_TEST_CLASS}"
  COMMAND "${CMAKE_COMMAND}" -E rm -rf "${JVM_TEST_CLASSES}"
  COMMAND "${CMAKE_COMMAND}" -E make_directory "${JVM_TEST_CLASSES}"
  COMMAND "${Java_JAVAC_EXECUTABLE}" --release 8 -Xlint:-options
          -cp "${JSRT_JAVARUNTIME_JAR}" -d "${JVM_TEST_CLASSES}" "${JVM_TEST_SRC}"
  DEPENDS "${JVM_TEST_SRC}" "${JSRT_JAVARUNTIME_JAR}"
  COMMENT "Compiling the JNI smoke test"
  VERBATIM)

add_custom_target(jsrt_test_jvm_classes ALL DEPENDS "${JVM_TEST_CLASS}")
add_dependencies(jsrt_test_jvm_classes jsrt_runtime jsrt_javaruntime)

# The sanitizer runtime cannot be loaded into an uninstrumented JVM, so the
# in-process JNI test is only registered for regular host builds.
if(NOT RUNTIME_OUTPUT_VARIANT STREQUAL "asan")
  add_test(NAME runtime.jni
    COMMAND "${Java_JAVA_EXECUTABLE}"
            "-Djava.library.path=$<TARGET_FILE_DIR:jsrt_runtime>"
            "-Djsrt.test.certs=${RUNTIME_ROOT_DIR}/tests/jvm/certs"
            -cp "${JSRT_JAVARUNTIME_JAR}:${JSRT_OKHTTP_JAR}:${JVM_TEST_CLASSES}"
            dev.jsruntime.JniSmoke)
  set_tests_properties(runtime.jni PROPERTIES TIMEOUT 240)
endif()

add_executable(jsrt_test_builtin_modules modules/test_builtin_modules.c)
target_include_directories(jsrt_test_builtin_modules PRIVATE
  "${RUNTIME_ROOT_DIR}/src/runtime"
  "${RUNTIME_ROOT_DIR}/src/runtime/internal"
  "${RUNTIME_ROOT_DIR}/src/modules/module")
target_link_libraries(jsrt_test_builtin_modules PRIVATE
  jsrt::runtime
  jsrt::quickjs)
jsrt_c_options(jsrt_test_builtin_modules)

add_test(NAME modules.builtins COMMAND jsrt_test_builtin_modules)
set_tests_properties(modules.builtins PROPERTIES TIMEOUT 60)

add_executable(jsrt_test_timers timers/test_timers.c)
target_include_directories(jsrt_test_timers PRIVATE
  "${RUNTIME_ROOT_DIR}/src/runtime"
  "${RUNTIME_ROOT_DIR}/src/runtime/internal")
target_link_libraries(jsrt_test_timers PRIVATE jsrt::runtime jsrt::quickjs)
jsrt_c_options(jsrt_test_timers)

add_test(NAME modules.timers COMMAND jsrt_test_timers)
set_tests_properties(modules.timers PROPERTIES TIMEOUT 60)

add_executable(jsrt_test_process process/test_process.c)
target_include_directories(jsrt_test_process PRIVATE
  "${RUNTIME_ROOT_DIR}/src/runtime"
  "${RUNTIME_ROOT_DIR}/src/runtime/internal"
  "${RUNTIME_ROOT_DIR}/src/modules/module")
target_link_libraries(jsrt_test_process PRIVATE
  jsrt::runtime
  jsrt::quickjs)
jsrt_c_options(jsrt_test_process)

add_test(NAME modules.process COMMAND jsrt_test_process)
set_tests_properties(modules.process PROPERTIES TIMEOUT 60)

add_executable(jsrt_test_buffer buffer/test_buffer.c)
target_include_directories(jsrt_test_buffer PRIVATE
  "${RUNTIME_ROOT_DIR}/src/runtime"
  "${RUNTIME_ROOT_DIR}/src/runtime/internal")
target_link_libraries(jsrt_test_buffer PRIVATE jsrt::runtime jsrt::quickjs)
jsrt_c_options(jsrt_test_buffer)

add_test(NAME modules.buffer COMMAND jsrt_test_buffer)
set_tests_properties(modules.buffer PROPERTIES TIMEOUT 60)

add_executable(jsrt_test_assert assert/test_assert.c)
target_include_directories(jsrt_test_assert PRIVATE
  "${RUNTIME_ROOT_DIR}/src/runtime"
  "${RUNTIME_ROOT_DIR}/src/runtime/internal"
  "${RUNTIME_ROOT_DIR}/src/modules/module")
target_link_libraries(jsrt_test_assert PRIVATE jsrt::runtime jsrt::quickjs)
jsrt_c_options(jsrt_test_assert)

add_test(NAME modules.assert COMMAND jsrt_test_assert)
set_tests_properties(modules.assert PROPERTIES TIMEOUT 60)

add_executable(jsrt_test_lazy_loading modules/test_lazy_loading.c)
target_include_directories(jsrt_test_lazy_loading PRIVATE
  "${RUNTIME_ROOT_DIR}/src/runtime"
  "${RUNTIME_ROOT_DIR}/src/runtime/internal"
  "${RUNTIME_ROOT_DIR}/src/modules/module")
target_link_libraries(jsrt_test_lazy_loading PRIVATE jsrt::runtime jsrt::quickjs)
jsrt_c_options(jsrt_test_lazy_loading)

add_test(NAME modules.lazy_loading COMMAND jsrt_test_lazy_loading)
set_tests_properties(modules.lazy_loading PROPERTIES TIMEOUT 60)

add_executable(jsrt_test_text_modules text/test_text_modules.c)
target_include_directories(jsrt_test_text_modules PRIVATE
  "${RUNTIME_ROOT_DIR}/src/runtime"
  "${RUNTIME_ROOT_DIR}/src/runtime/internal"
  "${RUNTIME_ROOT_DIR}/src/modules/module")
target_link_libraries(jsrt_test_text_modules PRIVATE jsrt::runtime jsrt::quickjs)
jsrt_c_options(jsrt_test_text_modules)

add_test(NAME modules.text COMMAND jsrt_test_text_modules)
set_tests_properties(modules.text PROPERTIES TIMEOUT 60)

add_executable(jsrt_test_url url/test_url.c)
target_include_directories(jsrt_test_url PRIVATE
  "${RUNTIME_ROOT_DIR}/src/runtime"
  "${RUNTIME_ROOT_DIR}/src/runtime/internal"
  "${RUNTIME_ROOT_DIR}/src/modules/module")
target_link_libraries(jsrt_test_url PRIVATE jsrt::runtime jsrt::quickjs)
jsrt_c_options(jsrt_test_url)

add_test(NAME modules.url COMMAND jsrt_test_url)
set_tests_properties(modules.url PROPERTIES TIMEOUT 60)

add_executable(jsrt_test_console console/test_console.c)
target_include_directories(jsrt_test_console PRIVATE
  "${RUNTIME_ROOT_DIR}/src/runtime"
  "${RUNTIME_ROOT_DIR}/src/runtime/internal"
  "${RUNTIME_ROOT_DIR}/src/modules/module")
target_link_libraries(jsrt_test_console PRIVATE jsrt::runtime jsrt::quickjs)
jsrt_c_options(jsrt_test_console)

add_test(NAME modules.console COMMAND jsrt_test_console)
set_tests_properties(modules.console PROPERTIES TIMEOUT 60)

add_executable(jsrt_test_os os/test_os.c)
target_include_directories(jsrt_test_os PRIVATE
  "${RUNTIME_ROOT_DIR}/src/runtime"
  "${RUNTIME_ROOT_DIR}/src/runtime/internal"
  "${RUNTIME_ROOT_DIR}/src/modules/module")
target_link_libraries(jsrt_test_os PRIVATE jsrt::runtime jsrt::quickjs)
jsrt_c_options(jsrt_test_os)

add_test(NAME modules.os COMMAND jsrt_test_os)
set_tests_properties(modules.os PROPERTIES TIMEOUT 60)

add_executable(jsrt_test_domain domain/test_domain.c)
target_include_directories(jsrt_test_domain PRIVATE
  "${RUNTIME_ROOT_DIR}/src/runtime"
  "${RUNTIME_ROOT_DIR}/src/runtime/internal"
  "${RUNTIME_ROOT_DIR}/src/modules/module")
target_link_libraries(jsrt_test_domain PRIVATE jsrt::runtime jsrt::quickjs)
jsrt_c_options(jsrt_test_domain)

add_test(NAME modules.domain COMMAND jsrt_test_domain)
set_tests_properties(modules.domain PROPERTIES TIMEOUT 60)

add_executable(jsrt_test_stream stream/test_stream.c)
target_include_directories(jsrt_test_stream PRIVATE
  "${RUNTIME_ROOT_DIR}/src/runtime"
  "${RUNTIME_ROOT_DIR}/src/runtime/internal"
  "${RUNTIME_ROOT_DIR}/src/modules/module")
target_link_libraries(jsrt_test_stream PRIVATE jsrt::runtime jsrt::quickjs)
jsrt_c_options(jsrt_test_stream)

add_test(NAME modules.stream COMMAND jsrt_test_stream)
set_tests_properties(modules.stream PROPERTIES TIMEOUT 60)

add_executable(jsrt_test_stream_extras stream/test_stream_extras.c)
target_include_directories(jsrt_test_stream_extras PRIVATE
  "${RUNTIME_ROOT_DIR}/src/runtime"
  "${RUNTIME_ROOT_DIR}/src/runtime/internal"
  "${RUNTIME_ROOT_DIR}/src/modules/module")
target_link_libraries(jsrt_test_stream_extras PRIVATE jsrt::runtime jsrt::quickjs)
jsrt_c_options(jsrt_test_stream_extras)

add_test(NAME modules.stream_extras COMMAND jsrt_test_stream_extras)
set_tests_properties(modules.stream_extras PROPERTIES TIMEOUT 60)

add_executable(jsrt_test_web_streams stream/test_web_streams.c)
target_include_directories(jsrt_test_web_streams PRIVATE
  "${RUNTIME_ROOT_DIR}/src/runtime"
  "${RUNTIME_ROOT_DIR}/src/runtime/internal"
  "${RUNTIME_ROOT_DIR}/src/modules/module")
target_link_libraries(jsrt_test_web_streams PRIVATE jsrt::runtime jsrt::quickjs)
jsrt_c_options(jsrt_test_web_streams)

add_test(NAME modules.web_streams COMMAND jsrt_test_web_streams)
set_tests_properties(modules.web_streams PROPERTIES TIMEOUT 60)

add_executable(jsrt_test_vm vm/test_vm.c)
target_include_directories(jsrt_test_vm PRIVATE
  "${RUNTIME_ROOT_DIR}/src/runtime"
  "${RUNTIME_ROOT_DIR}/src/runtime/internal"
  "${RUNTIME_ROOT_DIR}/src/modules/module")
target_link_libraries(jsrt_test_vm PRIVATE jsrt::runtime jsrt::quickjs)
jsrt_c_options(jsrt_test_vm)

add_test(NAME modules.vm COMMAND jsrt_test_vm)
set_tests_properties(modules.vm PROPERTIES TIMEOUT 60)

add_executable(jsrt_test_fs fs/test_fs.c)
target_include_directories(jsrt_test_fs PRIVATE
  "${RUNTIME_ROOT_DIR}/src/runtime"
  "${RUNTIME_ROOT_DIR}/src/runtime/internal"
  "${RUNTIME_ROOT_DIR}/src/modules/module")
target_link_libraries(jsrt_test_fs PRIVATE jsrt::runtime jsrt::quickjs)
jsrt_c_options(jsrt_test_fs)

add_test(NAME modules.fs COMMAND jsrt_test_fs)
set_tests_properties(modules.fs PROPERTIES TIMEOUT 60)

add_executable(jsrt_test_dns dns/test_dns.c)
target_include_directories(jsrt_test_dns PRIVATE
  "${RUNTIME_ROOT_DIR}/src/runtime"
  "${RUNTIME_ROOT_DIR}/src/runtime/internal"
  "${RUNTIME_ROOT_DIR}/src/modules/module")
target_link_libraries(jsrt_test_dns PRIVATE jsrt::runtime jsrt::quickjs)
jsrt_c_options(jsrt_test_dns)

add_test(NAME modules.dns COMMAND jsrt_test_dns)
set_tests_properties(modules.dns PROPERTIES TIMEOUT 60)

add_executable(jsrt_test_net net/test_net.c)
target_include_directories(jsrt_test_net PRIVATE
  "${RUNTIME_ROOT_DIR}/src/runtime"
  "${RUNTIME_ROOT_DIR}/src/runtime/internal"
  "${RUNTIME_ROOT_DIR}/src/modules/module")
target_link_libraries(jsrt_test_net PRIVATE jsrt::runtime jsrt::quickjs)
jsrt_c_options(jsrt_test_net)

add_test(NAME modules.net COMMAND jsrt_test_net)
set_tests_properties(modules.net PROPERTIES TIMEOUT 60)

add_executable(jsrt_test_dgram dgram/test_dgram.c)
target_include_directories(jsrt_test_dgram PRIVATE
  "${RUNTIME_ROOT_DIR}/src/runtime"
  "${RUNTIME_ROOT_DIR}/src/runtime/internal"
  "${RUNTIME_ROOT_DIR}/src/modules/module")
target_link_libraries(jsrt_test_dgram PRIVATE jsrt::runtime jsrt::quickjs)
jsrt_c_options(jsrt_test_dgram)

add_test(NAME modules.dgram COMMAND jsrt_test_dgram)
set_tests_properties(modules.dgram PROPERTIES TIMEOUT 60)

add_executable(jsrt_test_http http/test_http.c)
target_include_directories(jsrt_test_http PRIVATE
  "${RUNTIME_ROOT_DIR}/src/runtime"
  "${RUNTIME_ROOT_DIR}/src/runtime/internal"
  "${RUNTIME_ROOT_DIR}/src/modules/module")
target_link_libraries(jsrt_test_http PRIVATE jsrt::runtime jsrt::quickjs)
jsrt_c_options(jsrt_test_http)

add_test(NAME modules.http COMMAND jsrt_test_http)
set_tests_properties(modules.http PROPERTIES TIMEOUT 60)

add_executable(jsrt_test_worker_threads worker_threads/test_worker_threads.c)
target_include_directories(jsrt_test_worker_threads PRIVATE
  "${RUNTIME_ROOT_DIR}/src/runtime"
  "${RUNTIME_ROOT_DIR}/src/runtime/internal"
  "${RUNTIME_ROOT_DIR}/src/modules/module")
target_link_libraries(jsrt_test_worker_threads PRIVATE jsrt::runtime jsrt::quickjs)
jsrt_c_options(jsrt_test_worker_threads)

add_test(NAME modules.worker_threads COMMAND jsrt_test_worker_threads)
set_tests_properties(modules.worker_threads PROPERTIES TIMEOUT 60)

add_executable(jsrt_test_stubs stubs/test_stubs.c)
target_include_directories(jsrt_test_stubs PRIVATE
  "${RUNTIME_ROOT_DIR}/src/runtime"
  "${RUNTIME_ROOT_DIR}/src/runtime/internal"
  "${RUNTIME_ROOT_DIR}/src/modules/module")
target_link_libraries(jsrt_test_stubs PRIVATE jsrt::runtime jsrt::quickjs)
jsrt_c_options(jsrt_test_stubs)

add_test(NAME modules.stubs COMMAND jsrt_test_stubs)
set_tests_properties(modules.stubs PROPERTIES TIMEOUT 60)

add_executable(jsrt_test_global global/test_global.c)
target_include_directories(jsrt_test_global PRIVATE
  "${RUNTIME_ROOT_DIR}/src/runtime"
  "${RUNTIME_ROOT_DIR}/src/runtime/internal"
  "${RUNTIME_ROOT_DIR}/src/modules/module")
target_link_libraries(jsrt_test_global PRIVATE jsrt::runtime jsrt::quickjs)
jsrt_c_options(jsrt_test_global)

add_test(NAME modules.global COMMAND jsrt_test_global)
set_tests_properties(modules.global PROPERTIES TIMEOUT 60)

add_executable(jsrt_test_readline readline/test_readline_tty.c)
target_include_directories(jsrt_test_readline PRIVATE
  "${RUNTIME_ROOT_DIR}/src/runtime"
  "${RUNTIME_ROOT_DIR}/src/runtime/internal"
  "${RUNTIME_ROOT_DIR}/src/modules/module")
target_link_libraries(jsrt_test_readline PRIVATE jsrt::runtime jsrt::quickjs)
jsrt_c_options(jsrt_test_readline)

add_test(NAME modules.readline COMMAND jsrt_test_readline)
set_tests_properties(modules.readline PROPERTIES TIMEOUT 60)

add_executable(jsrt_test_temporal temporal/test_temporal.c)
target_include_directories(jsrt_test_temporal PRIVATE
  "${RUNTIME_ROOT_DIR}/src/runtime"
  "${RUNTIME_ROOT_DIR}/src/runtime/internal"
  "${RUNTIME_ROOT_DIR}/src/modules/module")
target_link_libraries(jsrt_test_temporal PRIVATE jsrt::runtime jsrt::quickjs)
jsrt_c_options(jsrt_test_temporal)

add_test(NAME modules.temporal COMMAND jsrt_test_temporal)
set_tests_properties(modules.temporal PROPERTIES TIMEOUT 60)

add_executable(jsrt_test_sqlite sqlite/test_sqlite.c)
target_include_directories(jsrt_test_sqlite PRIVATE
  "${RUNTIME_ROOT_DIR}/src/runtime"
  "${RUNTIME_ROOT_DIR}/src/runtime/internal"
  "${RUNTIME_ROOT_DIR}/src/modules/module")
target_link_libraries(jsrt_test_sqlite PRIVATE jsrt::runtime jsrt::quickjs)
jsrt_c_options(jsrt_test_sqlite)

add_test(NAME modules.sqlite COMMAND jsrt_test_sqlite)
set_tests_properties(modules.sqlite PROPERTIES TIMEOUT 60)

add_executable(jsrt_test_zlib zlib/test_zlib.c)
target_include_directories(jsrt_test_zlib PRIVATE
  "${RUNTIME_ROOT_DIR}/src/runtime"
  "${RUNTIME_ROOT_DIR}/src/runtime/internal"
  "${RUNTIME_ROOT_DIR}/src/modules/module")
target_link_libraries(jsrt_test_zlib PRIVATE jsrt::runtime jsrt::quickjs)
jsrt_c_options(jsrt_test_zlib)

add_test(NAME modules.zlib COMMAND jsrt_test_zlib)
set_tests_properties(modules.zlib PROPERTIES TIMEOUT 60)

add_executable(jsrt_test_wasm wasm/test_wasm.c)
target_include_directories(jsrt_test_wasm PRIVATE
  "${RUNTIME_ROOT_DIR}/src/runtime"
  "${RUNTIME_ROOT_DIR}/src/runtime/internal"
  "${RUNTIME_ROOT_DIR}/src/modules/module")
target_link_libraries(jsrt_test_wasm PRIVATE jsrt::runtime jsrt::quickjs)
jsrt_c_options(jsrt_test_wasm)

add_test(NAME modules.wasm COMMAND jsrt_test_wasm)
set_tests_properties(modules.wasm PROPERTIES TIMEOUT 60)

add_executable(jsrt_test_child_process child_process/test_child_process.c)
target_include_directories(jsrt_test_child_process PRIVATE
  "${RUNTIME_ROOT_DIR}/src/runtime"
  "${RUNTIME_ROOT_DIR}/src/runtime/internal"
  "${RUNTIME_ROOT_DIR}/src/modules/module")
target_link_libraries(jsrt_test_child_process PRIVATE jsrt::runtime jsrt::quickjs)
jsrt_c_options(jsrt_test_child_process)

add_test(NAME modules.child_process COMMAND jsrt_test_child_process)
set_tests_properties(modules.child_process PROPERTIES TIMEOUT 60)

add_library(jsrt_test_napi_addon MODULE napi/addon.c)
set_target_properties(jsrt_test_napi_addon PROPERTIES PREFIX "" OUTPUT_NAME napi_test_addon SUFFIX ".node")
target_include_directories(jsrt_test_napi_addon PRIVATE
  "${RUNTIME_ROOT_DIR}/3rdParty/node-api-headers/include")
jsrt_c_options(jsrt_test_napi_addon)

add_executable(jsrt_test_napi napi/test_napi.c)
target_include_directories(jsrt_test_napi PRIVATE
  "${RUNTIME_ROOT_DIR}/src/runtime"
  "${RUNTIME_ROOT_DIR}/src/runtime/internal"
  "${RUNTIME_ROOT_DIR}/src/modules/module")
target_compile_definitions(jsrt_test_napi PRIVATE
  ADDON_PATH="$<TARGET_FILE:jsrt_test_napi_addon>")
target_link_libraries(jsrt_test_napi PRIVATE jsrt::runtime jsrt::quickjs ${CMAKE_DL_LIBS})
jsrt_c_options(jsrt_test_napi)
add_dependencies(jsrt_test_napi jsrt_test_napi_addon)

add_test(NAME modules.napi COMMAND jsrt_test_napi)
set_tests_properties(modules.napi PROPERTIES TIMEOUT 60)

add_executable(jsrt_test_async async/test_async.c)
target_include_directories(jsrt_test_async PRIVATE
  "${RUNTIME_ROOT_DIR}/src/runtime"
  "${RUNTIME_ROOT_DIR}/src/runtime/internal"
  "${RUNTIME_ROOT_DIR}/src/modules/module")
target_link_libraries(jsrt_test_async PRIVATE jsrt::runtime jsrt::quickjs)
jsrt_c_options(jsrt_test_async)

add_test(NAME modules.async COMMAND jsrt_test_async)
set_tests_properties(modules.async PROPERTIES TIMEOUT 60)

add_executable(jsrt_test_module_ts module_ts/test_module_ts.c)
target_include_directories(jsrt_test_module_ts PRIVATE
  "${RUNTIME_ROOT_DIR}/src/runtime"
  "${RUNTIME_ROOT_DIR}/src/runtime/internal"
  "${RUNTIME_ROOT_DIR}/src/modules/module")
target_link_libraries(jsrt_test_module_ts PRIVATE jsrt::runtime jsrt::quickjs)
jsrt_c_options(jsrt_test_module_ts)

add_test(NAME modules.ts_wasm COMMAND jsrt_test_module_ts)
set_tests_properties(modules.ts_wasm PROPERTIES TIMEOUT 60)

add_executable(jsrt_test_http2 http2/test_http2.c)
target_include_directories(jsrt_test_http2 PRIVATE
  "${RUNTIME_ROOT_DIR}/src/runtime"
  "${RUNTIME_ROOT_DIR}/src/runtime/internal"
  "${RUNTIME_ROOT_DIR}/src/modules/module")
target_link_libraries(jsrt_test_http2 PRIVATE jsrt::runtime jsrt::quickjs Threads::Threads)
jsrt_c_options(jsrt_test_http2)

add_test(NAME modules.http2 COMMAND jsrt_test_http2)
set_tests_properties(modules.http2 PROPERTIES TIMEOUT 60)

add_executable(jsrt_test_util util/test_util.c)
target_include_directories(jsrt_test_util PRIVATE
  "${RUNTIME_ROOT_DIR}/src/runtime"
  "${RUNTIME_ROOT_DIR}/src/runtime/internal"
  "${RUNTIME_ROOT_DIR}/src/modules/module")
target_link_libraries(jsrt_test_util PRIVATE jsrt::runtime jsrt::quickjs)
jsrt_c_options(jsrt_test_util)

add_test(NAME modules.util COMMAND jsrt_test_util)
set_tests_properties(modules.util PROPERTIES TIMEOUT 60)

add_executable(jsrt_test_events events/test_events.c)
target_include_directories(jsrt_test_events PRIVATE
  "${RUNTIME_ROOT_DIR}/src/runtime"
  "${RUNTIME_ROOT_DIR}/src/runtime/internal"
  "${RUNTIME_ROOT_DIR}/src/modules/module")
target_link_libraries(jsrt_test_events PRIVATE jsrt::runtime jsrt::quickjs)
jsrt_c_options(jsrt_test_events)

add_test(NAME modules.events COMMAND jsrt_test_events)
set_tests_properties(modules.events PROPERTIES TIMEOUT 60)
