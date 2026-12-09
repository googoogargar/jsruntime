# SQLite component.
#
# The original sqlite repository (3rdParty/sqlite) is amalgamated locally at
# build time: configure + `make sqlite3.c sqlite3.h` run out of tree in
# build/.cmake/.../amalgamation, so the submodule stays pristine. The generated
# amalgamation is then compiled with the target toolchain.
#
# Products (build/sqlite/):
#   include/sqlite3.h, include/sqlite3ext.h
#   lib/libsqlite3.a
jsrt_component(sqlite)

set(SQLITE_SRC "${RUNTIME_ROOT_DIR}/3rdParty/sqlite")
jsrt_fail_if_missing("${SQLITE_SRC}/main.mk"
  "The sqlite submodule is missing. Run tools/deps/sync-submodules.sh")

set(SQLITE_GEN "${CMAKE_CURRENT_BINARY_DIR}/amalgamation")
set(SQLITE_C "${SQLITE_GEN}/sqlite3.c")
set(SQLITE_H "${SQLITE_GEN}/sqlite3.h")

# The amalgamation tools are host programs (jimsh, src-verify) built by
# sqlite's own build system: always use a host compiler, also when the target
# is Android. They produce architecture-independent text.
find_program(HOST_CC NAMES cc gcc clang REQUIRED
  DOC "Host C compiler used to run sqlite's amalgamation tools")
find_program(MAKE_EXECUTABLE NAMES gmake make REQUIRED
  DOC "GNU make, required by sqlite's amalgamation recipe")

add_custom_command(
  OUTPUT "${SQLITE_C}" "${SQLITE_H}"
  COMMAND "${CMAKE_COMMAND}" -E make_directory "${SQLITE_GEN}"
  COMMAND "${CMAKE_COMMAND}" -E env "CC=${HOST_CC}"
          /bin/sh "${SQLITE_SRC}/configure" --disable-shared --enable-static
  COMMAND "${CMAKE_COMMAND}" -E env "CC=${HOST_CC}"
          "${MAKE_EXECUTABLE}" sqlite3.c sqlite3.h
  WORKING_DIRECTORY "${SQLITE_GEN}"
  DEPENDS
    "${SQLITE_SRC}/main.mk"
    "${SQLITE_SRC}/Makefile.in"
    "${SQLITE_SRC}/tool/mksqlite3c.tcl"
    "${SQLITE_SRC}/tool/mksqlite3h.tcl"
  COMMENT "Amalgamating sqlite from 3rdParty/sqlite (out of tree)"
  VERBATIM)

add_library(jsrt_sqlite STATIC "${SQLITE_C}")
set_target_properties(jsrt_sqlite PROPERTIES OUTPUT_NAME sqlite3)
target_include_directories(jsrt_sqlite PUBLIC
  "$<BUILD_INTERFACE:${SQLITE_GEN}>")
target_compile_definitions(jsrt_sqlite PRIVATE
  SQLITE_THREADSAFE=1
  SQLITE_OMIT_LOAD_EXTENSION
  SQLITE_ENABLE_COLUMN_METADATA
  SQLITE_USE_URI=1)
# Generated third-party code: keep the build quiet.
target_compile_options(jsrt_sqlite PRIVATE -w)
add_library(jsrt::sqlite ALIAS jsrt_sqlite)

jsrt_stage_headers(jsrt_sqlite HEADERS "${SQLITE_H}" "${SQLITE_GEN}/sqlite3ext.h")
