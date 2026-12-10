# Build system

## Prerequisites

| Tool | Version used | Notes |
| --- | --- | --- |
| Linux x86_64 | Debian 13 | primary host for development and tests |
| CMake | ≥ 3.25 (3.31 used) | presets + `Ninja` |
| Ninja | ≥ 1.11 | generator for every preset |
| GCC/G++ | ≥ 13 (14 used) | host builds |
| JDK | 21+ (25 used) | for JNI headers (`jni.h`) and the Java/JAR deliverables |
| Python 3 | ≥ 3.9 (3.13 used) | dependency amalgamation and tooling |
| Android NDK | r29 (`29.0.14206865`) | Android cross builds; set `ANDROID_NDK_ROOT` |
| Android SDK | API 36/37 platforms | `ANDROID_SDK_ROOT`; only needed for the Java layer |
| GNU make | 4.x | sqlite's own amalgamation recipe (the generated sources are consolidated by its build system) |

Host builds require Linux: the event loop is epoll-based. Android builds use the
NDK's own CMake toolchain (`cmake/toolchains/android.cmake`), which locates the
NDK through `ANDROID_NDK_ROOT`, `ANDROID_NDK_HOME`, or the newest NDK under
`$ANDROID_SDK_ROOT/ndk`.

Non-interactive shells do not load the SDK's `env.sh`; source it (or export
`ANDROID_SDK_ROOT` / `ANDROID_NDK_ROOT`) before an Android build:

```sh
source /path/to/android-sdk/env.sh
tools/build.sh android arm64-v8a
```

## Commands

```sh
tools/build.sh host                  # Linux host build (tests included)
tools/build.sh host-debug            # Debug build
tools/build.sh host-asan             # ASan/UBSan build
tools/build.sh host-tools            # qjsc only (host tools for cross builds)
tools/build.sh android arm64-v8a     # Android arm64-v8a
tools/build.sh android armeabi-v7a   # Android armeabi-v7a
tools/build.sh android x86_64        # Android x86_64 (emulator)
tools/test.sh                        # build + run ctest on the host preset
```

The scripts are thin wrappers around CMake presets (`CMakePresets.json`); the
same commands work directly:

```sh
cmake --preset host && cmake --build --preset host && ctest --preset host
```

## Product layout

Every component writes its products under `build/<name>/` with the standard
`bin/include/lib` structure. Android builds insert the ABI:

```
build/
├── quickjs/
│   ├── bin/qjsc                 # host only
│   ├── include/quickjs*.h
│   └── lib/libquickjs{,-libc}.a
├── runtime/
│   ├── include/jsrt/loop.h      # only new runtime API header
│   ├── include/jni.h, jni_md.h  # platform JNI headers (NDK / JDK)
│   ├── include/node_api*.h      # Node-API headers
│   └── lib/libjsruntime.so      # host
├── module/lib/libjsrt_module.a    # CommonJS loader (bytecode + native primitives)
├── javaruntime/lib/jsruntime.jar  # Java bridge used by embedders and tests
└── runtime/arm64-v8a/lib/libjsruntime.so   # Android
```

CMake object files live under `build/<preset>/obj/` (`RUNTIME_OBJ_DIR`), never
inside the product directories.

Development builds that must not clobber the default host products set
`RUNTIME_OUTPUT_VARIANT` (`debug`, `asan`), which inserts an extra path segment:
`build/runtime/asan/lib/libjsruntime.so`. Android builds use the ABI segment
instead. The default `host` preset uses the plain `build/<name>/{bin,include,lib}`
layout.

### JNI bridge and Java jar

`lib/runtime` implements the native methods of `dev.jsruntime.JsRuntime` and
exports `JNI_OnLoad`; `lib/javaruntime` compiles the Java class into
`build/javaruntime/lib/jsruntime.jar` (Java 8 bytecode, plain `java.*` only, so
the same jar works on Android and in the host JNI tests). The JNI header set
(NDK sysroot on Android, JDK on the host) and the Node-API headers are staged
into `build/runtime/include` as part of the SDK.

### Amalgamated dependencies

`sqlite` and `ada` are amalgamated locally by their own build systems, out of
tree, during the build (no prebuilt amalgamation artifacts are downloaded):

- `sqlite`: `configure` + `make sqlite3.c sqlite3.h` in
  `build/.cmake/.../amalgamation/`, using a host compiler for sqlite's own
  jimsh/lemon tools; the generated `sqlite3.c` is then compiled for the target.
- `ada`: `singleheader/amalgamate.py` writes `ada.h`/`ada.cpp` into the component
  build directory before the C++20 library is compiled.

## JavaScript bytecode pipeline

The runtime's JavaScript sources are compiled to QuickJS bytecode at build time:

1. `lib/quickjs` builds `build/quickjs/bin/qjsc` (host builds).
2. `lib/runtime/CMakeLists.txt` runs `qjsc -c -N <name>` over each
   `src/runtime/js/*.js`, producing a C array of bytecode.
3. The generated C file is compiled into `libjsruntime.so`; at run time the
   context evaluates it with `JS_ReadObject(JS_READ_OBJ_BYTECODE)`.

Cross builds cannot execute target binaries, so they consume the host `qjsc`:

```sh
tools/build.sh host-tools            # produces build/quickjs/bin/qjsc
cmake --preset android-arm64 \
  -DQJSC_EXECUTABLE=$PWD/build/quickjs/bin/qjsc
```

`tools/build.sh android` does this automatically.

## Adding a component

1. Put sources under `src/<name>/` (or use an existing submodule in
   `3rdParty/<name>/`).
2. Create `lib/<name>/CMakeLists.txt`:

   ```cmake
   jsrt_component(<name>)                  # output dirs build/<name>/{bin,include,lib}
   add_library(jsrt_<name> STATIC ...)     # or SHARED
   target_include_directories(jsrt_<name> PUBLIC ...)
   jsrt_c_options(jsrt_<name>)             # first-party flags
   add_library(jsrt::<name> ALIAS jsrt_<name>)
   jsrt_stage_headers(jsrt_<name> DEST jsrt HEADERS <public headers>)
   ```

3. Register it in the top-level `CMakeLists.txt` with
   `jsrt_add_component(<name>)`. Builtin Node modules are additionally listed
   in `JSRT_BUILTIN_MODULES`; the generated registry calls their
   `jsrt_<name>_install()` hooks.
4. Add tests under `tests/<area>/` and link the component.

A builtin module subproject has this shape and is created by the
`jsrt_builtin_module(<name>)` helper:

```
src/modules/<name>/module.h            install hook declaration
src/modules/<name>/src/<name>.c        jsrt_builtin_module_register(...)
src/modules/<name>/js/<name>.js        CommonJS source (precompiled)
lib/<name>/CMakeLists.txt              jsrt_builtin_module(<name>)
```

Third-party build systems also live in `lib/<name>/` and may not modify sources
in `3rdParty/`; generated sources (amalgamations) are written to the component
build directory.

## Android specifics

- `ANDROID_ABI` selects the ABI and becomes the output-path segment.
- `ANDROID_PLATFORM=android-26` is the default; raise only with a documented
  reason.
- `ANDROID_STL=c++_static`: the single `libjsruntime.so` is self-contained.
- Only `libpthread` (merged into libc on Android), `libz`, `libm` and `libdl`
  may be linked; no OpenSSL, no ICU.
- JNI symbols are exported explicitly (`JNI_OnLoad`, native methods).

## Troubleshooting

- **`quickjs submodule missing`** — run `tools/deps/sync-submodules.sh`.
- **`No JavaScript bytecode compiler available`** — build the host-tools preset
  or pass `-DQJSC_EXECUTABLE=...`.
- **NDK not found** — export `ANDROID_NDK_ROOT` or install an NDK under
  `$ANDROID_SDK_ROOT/ndk`.

## Release size

Android builds compile the RelWithDebInfo preset with `-Os` plus
`-fno-unwind-tables -fno-asynchronous-unwind-tables` (size-first optimisation)
and strip debug symbols from `libjsruntime.so` at build time
(`JSRT_STRIP_PRODUCTS`, default ON) using the NDK's `llvm-strip
--strip-unneeded`; JNI exports and dynamic symbols are preserved. Host builds
keep their symbols for debugging and tests. The release workflow refuses to
publish a library that still reports `not stripped`.

## npm bundles

`tools/npm/build-bundles.sh` installs the pinned npm dependencies
(`minimatch`, `acorn`, `@js-temporal/polyfill`) plus esbuild and emits single
CommonJS bundles under `build/npm/bundles/`. They are generated by the `npm`
component during the build, are available as the `acorn`/`minimatch` runtime
extensions and back the `node:temporal` module. CI caches the npm cache and
`node_modules` so the pinned downloads happen once per dependency set.
