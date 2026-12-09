# JSRuntime — a mobile JavaScript runtime with Node.js compatibility

JSRuntime is an embeddable JavaScript runtime for Android (and other POSIX hosts)
that aims for behavioural compatibility with Node.js. The JavaScript engine is
QuickJS; the runtime core wraps it with an event loop (nextTick, microtasks,
epoll, timers) and a set of subprojects that implement the Node.js standard
library on top of it.

## Deliverables

1. **`libruntime.so`** — the runtime shared library. It bundles the runtime core
   and all module implementations; the JavaScript bootstrap sources are
   pre-compiled to QuickJS bytecode (`.qbc`) at build time. The library exposes
   JNI entry points for the host Java layer.
2. **OkHttp single jar** — the Java-side HTTP client bundle used by the
   `http`/`https`/`http2` client subprojects (a single jar including all of its
   dependencies).

## CI

GitHub Actions builds and tests the host runtime on every push to `main`
(`ci.yml`); pushing a `yyyymmdd-iii` tag cross-builds the Android arm64-v8a and
x86_64 runtimes and publishes a release with the runtime libraries, the
bundled OkHttp jar and checksums (`release.yml`).

## License

JSRuntime is licensed under the **GNU Lesser General Public License, version 3
(LGPL-3.0-only)**. See [LICENSE](LICENSE) for the full text.

The runtime is delivered as a dynamically linked shared library; applications
may link against it under the LGPL's relinking requirements. Third-party
components under `3rdParty/` keep their own upstream licenses (see their
respective `LICENSE` files), and the bundled OkHttp jar retains the Apache-2.0
license of the OkHttp/Okio/Kotlin components.

## Releases

Release tags use the date-based format `yyyymmdd-iii` (Asia/Shanghai), for
example `20261209-001` (the first release of 2026-12-09); published builds are
listed at <https://github.com/googoogargar/jsruntime/releases>. Pushing such a tag
runs the GitHub Actions release workflow, which builds the Android arm64-v8a
and x86_64 runtimes plus the bundled OkHttp jar and publishes them as release
artifacts. See [docs/release.md](docs/release.md).

## Repository layout

```
3rdParty/      git submodules: third-party C/C++ sources (never edited in place)
src/           source of every first-party subproject (one path per subproject)
  runtime/     runtime core: QuickJS wrapper, event loop, ShadowRealm, JNI
  threadpool/  general purpose thread pool (size 2) attached to the loop
  modules/     Node.js modules, each its own subproject
  napi/        N-API / libuv compatibility layer
  wasm/        WebAssembly runtime integration
  global/      Node.js global objects
  intl/        Intl, TextDecoder, buffer.transcode via ART/Java
  temporal/    Temporal polyfill bridge
lib/           build system for every dependency and subproject (lib/<name>)
build/         build products, standard bin/include/lib layout (git-ignored)
java/          Java sources: okhttp bundle, JNI-backed crypto/intl helpers
npm/           npm dependencies prepackaged as bundles into the runtime
cmake/         shared CMake modules and toolchain files
docs/          architecture, build, dependency and coding conventions
tests/         native and JavaScript test suites
tools/         developer scripts (build, test, dependency sync)
```

## Building

See [docs/build.md](docs/build.md). The short version for a host build:

```sh
tools/build.sh host
tools/test.sh host
```

## Documentation

- [docs/architecture.md](docs/architecture.md) — runtime architecture and thread model
- [docs/build.md](docs/build.md) — build system, presets and outputs
- [docs/dependencies.md](docs/dependencies.md) — third-party pins and policies
- [docs/conventions.md](docs/conventions.md) — code and repository hygiene
- [docs/roadmap.md](docs/roadmap.md) — component status and milestones
