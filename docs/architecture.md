# Architecture

JSRuntime is a mobile JavaScript runtime with Node.js compatibility. It embeds
QuickJS, owns a POSIX event loop, and implements the Node.js standard library as
a set of independent subprojects. This document records the architecture and the
rules every subproject must follow. It is a living document: update it together
with the code.

## 1. Deliverables and constraints

| Deliverable | Produced by | Output |
| --- | --- | --- |
| `libjsruntime.so` | `lib/runtime` + every module subproject | `build/runtime/<abi>/lib/libjsruntime.so` |
| OkHttp bundle jar | `java/okhttp` | `build/okhttp/lib/okhttp-bundle.jar` |

Constraints that shape everything else:

- **Target**: Android API 26+ (arm64-v8a, armeabi-v7a, x86_64), developed and
  tested against a Linux host build of the same sources.
- **Size**: no bundled OpenSSL, no bundled ICU. TLS/crypto and Intl are reached
  through JNI into the Java standard library / ART. Only the algorithms the
  platform actually provides are exposed.
- **One runtime library**: modules are linked into `libjsruntime.so`. Their
  JavaScript is precompiled to QuickJS bytecode (`.qbc`) and embedded, so the
  shipped library contains no JavaScript source parser work for its own code.
- **Threading**: exactly one thread executes JavaScript. Blocking and CPU-heavy
  work is delegated to two pools (general, fs) and to Java/OkHttp.
- **Compatibility**: observable behaviour of the listed Node.js modules is the
  reference; deviations are limited to the documented platform differences
  (`os`, `process`, and the internal-only `console`/`readline`/`tty`).

## 2. Process and thread model

```
                 Android app process
 ┌──────────────────────────────────────────────────────────────┐
 │  Java layer                                                  │
 │   · OkHttp client bridge      · javax.crypto / java.security │
 │   · Runtime.exec() children   · java.text / ICU-backed Intl  │
 │                     ▲ JNI (per-thread JNIEnv)                │
 │ ────────────────────┼─────────────────────────────────────── │
 │  libruntime.so       │                                        │
 │  ┌───────────────────┴───────────────┐                       │
 │  │ loop thread (all JavaScript)      │                       │
 │  │  epoll ─ timers ─ nextTick/jobs   │                       │
 │  └───────┬───────────────┬───────────┘                       │
 │          │ self-pipe     │ self-pipe                         │
 │  ┌───────▼──────┐  ┌─────▼─────────┐  ┌────────────────────┐  │
 │  │ thread pool  │  │ fs I/O pool   │  │ net/http/epoll fds │  │
 │  │ size 2       │  │ size 8        │  │ (llhttp/nghttp2)   │  │
 │  └──────────────┘  └───────────────┘  └────────────────────┘  │
 └──────────────────────────────────────────────────────────────┘
```

Rules:

1. JavaScript values are only touched on the loop thread. Worker threads only
   touch their own payload structs and post results back with
   `jsrt_loop_post_threadsafe()`.
2. Every native thread that calls back into Java caches its own `JNIEnv`
   (`AttachCurrentThread`); the thread pool owns two such handles, one per
   worker. Never share a `JNIEnv` across threads.
3. File operations are never dispatched to the general pool: they either use the
   dedicated fs pool or wait in epoll. This keeps the two general workers
   available for crypto, DNS, sqlite, zlib and N-API work.
4. Signals (SIGCHLD, SIGINT, ...) are handled with `signalfd`/self-pipe and
   integrated as regular epoll descriptors, never with JS-level signal handlers.

## 3. Event loop

The loop is the only new public API (`include/jsrt/loop.h`). It provides:

- `jsrt_loop_next_tick()` — Node-style nextTick queue.
- `jsrt_loop_post_threadsafe()` — cross-thread queue + self-pipe wakeup.
- `jsrt_loop_add_fd/update_fd/remove_fd()` — level-triggered epoll readiness;
  `add_fd_ex()` registers internal plumbing (thread pool completion pipe)
  without keeping the loop alive.
- `jsrt_loop_ref/unref()` — keeps the loop alive for outstanding asynchronous
  requests that do not own a keep-alive fd.
- `jsrt_loop_add_timer/cancel_timer()` plus `add_timer_ex()`/`timer_set_ref()`
  — monotonic timer heap, one-shot and periodic, with Node.js Timeout ref/unref
  semantics (unref'd timers never keep the loop alive).
- `jsrt_loop_flush_microtasks()` — QuickJS job queue (promise reactions).
- `jsrt_loop_run()` / `jsrt_loop_stop()` / `jsrt_loop_is_alive()`.

One iteration is ordered as follows, matching Node.js semantics closely enough
that modules can rely on it:

1. Drain the nextTick queue completely (callbacks may enqueue more).
2. Drain QuickJS jobs (microtasks).
3. Repeat 1–2 until both queues are empty.
4. `epoll_wait` with a timeout derived from the earliest timer.
5. Dispatch I/O callbacks; flush nextTick + microtasks after each callback.
6. Run due timers in deadline order; flush nextTick + microtasks after each.
7. Loop while there is work: queued tasks/jobs, timers, keep-alive fds,
   outstanding references. A loop with nothing alive returns before blocking
   in epoll, so idle internal pipes (thread pool, fs pool) never pin the
   process.

Uncaught exceptions in microtasks stop the loop and surface as an error from
`jsrt_loop_run()`; the context layer reports them. Promises rejected without a
handler are tracked through QuickJS' host rejection tracker and reported as
uncaught rejections when the loop goes idle.

## 4. QuickJS integration

- Source: `3rdParty/quickjs` (bellard/quickjs, latest release).
- Compiled **without** `CONFIG_TEMPORAL_INTL`: the Intl and Temporal subsystems
  and their data (`intl/`, `temporal/`, `locale-data.c`, `tzdata_generated.c`)
  are excluded. `libregexp` and `libunicode` data remain because they are part of
  the core engine. Intl and Temporal are provided by their own subprojects.
- The runtime exposes only the event-loop header on top of the QuickJS API.
  Modules without asynchronous needs use the QuickJS C API directly.
- **ShadowRealm** is implemented on top of QuickJS: each realm owns a separate
  `JSContext` on the same runtime (own global object and intrinsics) while
  timers and microtasks keep running on the single event loop. Values crossing
  the boundary are restricted to primitives; object/function completions raise
  `TypeError`. Realm contexts are tracked by the owning runtime context: GC
  finalizers only queue them, and they are freed at safe points (outside
  JavaScript execution), so creating many realms does not leak contexts.
  `evaluate()` is complete for primitives; `importValue()` and callable wrapping
  arrive with the module system. Worker threads build their pseudo
  multi-threading model on these realm contexts.
- **Bytecode**: JavaScript sources of the runtime (`src/*/js/*.js`) are compiled
  at build time with `qjsc -c` into C arrays and linked into the library. The
  bootstrap is evaluated when the context is created; module sources are
  evaluated by the module system from their embedded bytecode.

## 5. Subprojects

| Subproject | Path | Responsibility |
| --- | --- | --- |
| runtime core | `src/runtime` | QuickJS context, event loop, ShadowRealm, JNI entry points |
| thread pool | `src/threadpool` | size-2 pool, self-pipe into epoll, per-worker JNIEnv |
| modules | `src/modules/<name>` | Node.js modules, one subproject per module |
| napi | `src/napi` | N-API + libuv shim (uv backed by the pool) |
| wasm | `src/wasm` | wasm3 integration, WebAssembly JS API, no JIT |
| global | `src/global` | Node.js globals (process, console, Buffer, ...) |
| intl | `src/intl` | Intl built-ins, `TextDecoder`, `buffer.transcode` via JNI |
| temporal | `src/temporal` | Temporal polyfill bridge |
| java | `java/` | okhttp bundle, JNI-backed crypto/Intl/child-process helpers |

Every subproject keeps its build system in `lib/<name>/CMakeLists.txt` and emits
into `build/<name>/{bin,include,lib}`.

## 6. Node.js module compatibility

Implemented strictly against Node.js behaviour: `assert`, async context, async
hooks, `buffer`, `domain`, `events`, `stream` / `stream/iter`, `path`,
`punycode`, `querystring`, `string_decoder`, `timers`, `url`, `util`, `vm`, web
streams, `console`, `readline`, `tty` (observable behaviour only for the last
three). Implemented so far: `events`, `path`, `buffer`, `assert`, `timers`,
`punycode`, `querystring`, `string_decoder`, `url` (ada-backed WHATWG URL),
`console`, `os`, `domain`, `fs` (dedicated 8-thread I/O pool, streams, recursive inotify/polled watchers, statfs
and the full POSIX metadata API), `dns` (POSIX
resolver on the general pool), `net` (TCP over epoll), `dgram` (UDP over epoll),
`http` (llhttp server + OkHttp client), `https` (OkHttp client),
`crypto`/`webcrypto` (JNI to Java/ART: JCE AES/RSA-OAEP/ECDSA; WebCrypto key
operations), `tls` (JNI to Java
JSSE) and `intl` (JNI to Java/ART), `temporal` (bundled
polyfill), `worker_threads` (ShadowRealm
pseudo workers and broadcast messaging), the degraded `diagnostic_channel`/`inspector`/`perf_hooks`/`v8`
stubs, the `global` platform objects (EventTarget, Abort*, Blob/File,
structuredClone (with transfer lists), queueMicrotask/performance/
crypto/navigator globals), `sqlite` (sync + thread-pool async), `zlib` (zlib/brotli/zstd, sync + thread-pool async), `wasm` (wasm3 interpreter, no JIT, host function/global imports, read-only table exports, Module descriptor queries), `child_process` (JNI Runtime.exec), `http2` (nghttp2 h2c/TLS server; OkHttp client API), `napi` (N-API subset + .node loader, classes/wrap/externals/threadsafe
functions), `async_hooks`/`async_context` (timers/nextTick/fs/dns/net integrated), and the degraded `readline`/`tty` modules,
the `stream`
core classes, the Web Streams API, `vm` (realm-backed contexts) and the core
`util` helpers. `process.stdout`/`stderr` are written
synchronously; `console` formats through `util.format`/`util.inspect`.

Platform-specific: `os`, `process`. The `process` module is built on native
primitives for cwd/env/pid/platform/arch, a monotonic clock (`hrtime`), and
synchronous `stdout`/`stderr` writes; `process.nextTick` uses the loop's
nextTick queue and `process.exit()` records the exit code and stops the loop
(the JNI `run()` returns it). `stdin` via epoll and signal self-pipes arrive
with the stream/process milestones. `timers` provides Timeout objects with
ref/unref/refresh on top of the loop timers.

Networking and I/O:

- `net`, `dgram`: POSIX sockets, epoll.
- `http`, `https`, `http2`: client side goes through OkHttp over JNI (the only
  stable mobile HTTP client); server side is implemented on llhttp/nghttp2 with
  epoll.
- `fs`: dedicated 8-worker I/O pool or epoll; never the general pool.
- `dns`: POSIX resolver on the general pool.
- `zlib`, `zlib/iter`: deferred to `fs` for file work, computation on the
  general pool.
- `sqlite`: general pool.
- `child_process`: spawn semantics only; every child is created with Java
  `Runtime.exec()` over JNI; `fork` is approximated by spawn.
- `crypto`, `webcrypto`, `tls`: JNI into Java/ART crypto; async payloads on the
  general pool with the correct `JNIEnv`.

Degraded, pure-JS no-op stubs (must not throw when loaded): diagnostic channel,
inspector, performance hooks, `v8`.

## 7. Module system

Implemented as its own subproject (`src/modules/module`, `lib/module`):

- The loader is JavaScript (`js/loader.js`) precompiled to bytecode; the C side
  supplies filesystem/compiler primitives, the builtin registry and the
  main-module entry point.
- CommonJS semantics: relative/absolute requests, `node_modules` lookup walking
  upwards, `.js`/`.json` extension probing, directory `index`, `package.json`
  `main`, module cache, circular dependencies (partial exports), `module`
  object with `exports`/`filename`/`children`/`loaded`, `require.resolve`,
  `require.cache`, `require.main`, `__filename`/`__dirname`, shebang stripping.
- Builtin modules are their own subprojects (`src/modules/<name>`, `lib/<name>`),
  generated through the `jsrt_builtin_module()` CMake helper (module.h,
  src/<name>.c, js/<name>.js).
- **Lazy loading (cold start)**: the generated registry only declares
  per-context providers (`jsrt_module_register_provider`); module bytecode is
  evaluated the first time the module is required. Node.js globals that must
  exist at startup (`process`, `Buffer`, `setTimeout`/`setInterval`/
  `setImmediate` and their clears) are defined as lazy accessors that load the
  corresponding module on first property access and then replace themselves
  with the real value. Creating a context therefore evaluates only the engine
  bootstrap, the loader and the ShadowRealm intrinsic, independent of how many
  builtin modules are linked in.
  Their CommonJS sources are precompiled with the wrapper
  (`jsrt_precompile_cjs_js`) and registered by
  `jsrt_builtin_module_register()`. The top-level `JSRT_BUILTIN_MODULES` list
  generates `jsrt_builtin_modules_install()`, which the runtime core calls, so
  adding a module only touches its own subproject plus that list.
  Resolution accepts `node:<name>` and bare `<name>`, from embedded bytecode
  rather than the filesystem.
- `jsrt_module_load_main()` is the embedding entry point (and the future JNI
  `loadMain`).

Still to come: ESM (syntax detection, import maps/attributes, CJS interop),
TypeScript type stripping, wasm module imports, symlink realpath, package
`exports`/`imports` maps, and module-based stack traces for all loaders.

## 8. JNI boundary

`libruntime.so` exports `JNI_OnLoad` (caches the `JavaVM` and injects it into
the context thread pool so workers attach their own `JNIEnv`) and the native
methods of `dev.jsruntime.JsRuntime`: create/destroy a context, evaluate a
script, run the loop. All calls must happen on the thread that created the
instance; that thread becomes the loop thread while `run()` executes. Script
exceptions and unhandled rejections are converted to `RuntimeException` with
the formatted JS message. The Java class is built into `jsruntime.jar`
(`lib/javaruntime`) and the JNI/Node-API headers are staged into the SDK include
directory.

## 9. Error handling and diagnostics

- Native errors use `jsrt_status` codes internally and become JS exceptions at
  the boundary.
- Uncaught exceptions and unhandled rejections are reported and terminate the
  loop, mirroring Node.js.
- Debug-only subsystems are stubs; the runtime must be usable without them.

## 10. Testing strategy

- Host build runs the native test suite (`tests/`), exercising loop semantics,
  module behaviour and integration with a real filesystem/network.
- Behavioural tests are written per module; shared helpers live in `tests/`.
- Android builds are compile/link verified on every change; on-device runs are
  part of release validation.
- Future: test262 subset for the engine/ShadowRealm, Node.js compatibility
  tests imported selectively.

## 11. Status

See [roadmap.md](roadmap.md) for the component-by-component status.

## License

The project is released under the GNU Lesser General Public License v3
(LGPL-3.0-only); see [LICENSE](../LICENSE).
