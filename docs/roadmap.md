# Roadmap and status

This file tracks the implementation status of every subproject. It is updated
at the end of each working round; the source of truth for behaviour is the code
plus its tests.

Legend: ✅ done · 🚧 in progress · ⬜ not started · 🧪 stub/degraded

## Milestones

1. **Foundation** — monorepo, pinned dependencies, build system for host and
   Android, event loop core with tests. ✅
2. **Concurrency and Java bridge** — general thread pool (size 2, self-pipe,
   per-thread JNIEnv) ✅ done; JNI runtime bootstrap, module system skeleton and
   ShadowRealm still pending.
3. **Core modules wave 1** — path, url, querystring, punycode, string_decoder,
   assert, events, buffer, timers, utils.
4. **Streams and fs** — stream, stream/iter, web streams, fs with its own
   8-thread I/O pool.
5. **Networking** — net, dgram, http/https/http2 server (llhttp/nghttp2) and
   OkHttp client bridge + single jar.
6. **Platform services** — crypto/webcrypto/tls via JNI, dns, zlib/zlib-iter,
   sqlite, zstd/brotli.
7. **Ecosystem** — napi + uv shim, wasm (wasm3, no JIT), vm, worker threads via
   ShadowRealm, global, os/process, intl/temporal, degraded stubs.
8. **Delivery** — full qbc embedding, JNI API finalisation, size/perf tuning,
   release packaging.

## Components

| Component | Status | Notes |
| --- | --- | --- |
| Build system (host + Android) | ✅ | CMake presets, NDK r29, product layout |
| Third-party submodules | ✅ | 8 deps pinned to latest releases |
| quickjs integration | ✅ | built without Temporal/Intl data; qjsc pipeline |
| Event loop (`jsrt/loop.h`) | ✅ | epoll, timers, nextTick, microtasks, self-pipe, rejection tracking |
| Runtime context + qbc bootstrap | ✅ | `JS_ReadObject` bootstrap, max stack, error reporting |
| Host test suite | ✅ | event-loop semantics (6 scenarios) |
| General thread pool (size 2) | ✅ | self-pipe in epoll, per-worker JNIEnv, shutdown drains queue |
| JNI runtime bootstrap (`JNI_OnLoad`, Java API) | ✅ | `dev.jsruntime.JsRuntime`: create/eval/run/destroy, exceptions as Java exceptions |
| JNI/Node-API SDK headers | ✅ | `jni.h` + `jni_md.h` and node-api headers staged in `build/runtime/include` |
| ShadowRealm | 🚧 | own realm context + intrinsics, evaluate() primitives, error propagation, **importValue() via the owner module loader (primitive exports)**; wrapped cross-realm callables and full module namespace semantics pending |
| Module system (CJS/ESM, TS strip, wasm imports) | 🚧 | CJS v1: resolver, cache, circular deps, package.json main, node_modules, JSON, builtin registry, shebang; ESM/TS/wasm/import maps pending |
| `assert` | ✅ | ok/equal/notEqual/strictEqual/deepStrictEqual/notDeepStrictEqual/**partialDeepStrictEqual**, throws/doesNotThrow/rejects/doesNotReject, match/doesNotMatch, ifError/fail, AssertionError (operator/actual/expected), strict namespace and CallTracker |
| `events` | ✅ | EventEmitter (once/on/off/prepend/remove/emit/error), static helpers, `events.on`/`once` with signal and **EventEmitterAsyncResource** |
| `path` | ✅ | posix/win32 variants, join/resolve/normalize, dirname/basename/extname, parse/format, relative/isAbsolute/sep/delimiter, toNamespacedPath, **matchesGlob** |
| builtin module registry | ✅ | generated lazy providers from JSRT_BUILTIN_MODULES; CommonJS bytecode wrapper pipeline |
| lazy builtin loading | ✅ | providers registered at startup, bytecode evaluated on first require; process/Buffer/timer globals are lazy accessors; no builtin loaded by context creation |
| `buffer` | ✅ | Buffer from/alloc/allocUnsafe, byteLength/compare/concat/isBuffer, isEncoding/fromHex/toHex, read/write numeric + string accessors, subarray/slice/copy/equals/includes/indexOf/**lastIndexOf**/fill/swap, iterators, atob/btoa, Blob interop |
| `domain` | ✅ | Domain extends EventEmitter: run/bind/intercept/add/remove/dispose/enter/exit, error routing and active stack |
| `stream` | 🚧 | Readable/Writable/Transform/Duplex/PassThrough, pipeline/finished, iter helpers, Readable.from/wrap, Node↔Web conversions, duplexPair, compose, **addAbortSignal/get+setDefaultHighWaterMark**, aborted getters; exotic helpers remain |
| `stream/iter` | ✅ | iterate/values/collect/map plus **filter/reduce/toArray/forEach/flatMap/take/drop/some/every/find** helpers over async-iterable streams |
| `stream/promises` | ✅ | promise pipeline() and finished() |
| `stream/consumers` | ✅ | buffer/text/json/arrayBuffer/**blob** consumption over readable streams |
| `punycode` | ✅ | RFC 3492 encode/decode, ucs2, toASCII/toUnicode; verified against Node |
| `querystring` | ✅ | parse/stringify (custom separators, maxKeys, decode options), escape/unescape, **unescapeBuffer** and decode/encode aliases |
| `string_decoder` | ✅ | utf8/utf16le/base64 streaming with held partial sequences (including lone surrogates), text(); verified against Node |
| `timers` | ✅ | setTimeout/setInterval/setImmediate, ref/unref/hasRef/refresh, args, ordering; **timers/promises (setTimeout/setImmediate/setInterval/scheduler, AbortSignal)** |
| `url` | ✅ | WHATWG URL/URLSearchParams (ADA), canParse/parse statics, **createObjectURL/revokeObjectURL with blob: fetch**, urlToHttpOptions, pathToFileURL/fileURLToPath, domainToASCII/Unicode, legacy parse/format/resolve |
| `util` | ✅ | inspect/format with custom symbols, promisify/callbackify, parseArgs, parseEnv, styleText, getCallSites, **stripVTControlCharacters**, transferable abort helpers, types (typed arrays, boxed primitives, KeyObject/CryptoKey, weak collections) |
| `vm` | 🚧 | realm-backed contexts: runInThisContext/createContext/runInContext/runInNewContext/Script/compileFunction/isContext, timeout option, Script.createCachedData (empty Buffer); cross-realm values copy by JSON (documented V8 differences) |
| web streams | 🚧 | node:stream/web: ReadableStream/BYOB/tee, WritableStream, TransformStream, TextEncoder/DecoderStream, **CompressionStream/DecompressionStream**, queuing strategies, lazy globals; advanced byte-stream semantics pending |
| `console` | ✅ | Console class and global: log/info/debug/warn/error/dir/table/assert/count/time/group, indentation, **timeStamp/profile/profileEnd/dirxml** |
| `readline`, `tty` | ✅ | Interface/promises with question signal, ANSI cursor controls; tty.ReadStream/WriteStream (isTTY, raw mode, isPaused, color/window helpers) |
| `os`, `process` | 🚧 | os EOL/constants/uname/cpus/memory/priority/uid-gid; process env/cwd/argv/execArgv/title/release/features/report, version/hrtime/memory/cpuUsage/resourceUsage/nextTick/exit/warnings/umask/getBuiltinModule/active-resource shims, sync stdout/stderr, stdin epoll, signals self-pipe, kill, loadEnvFile |
| `dns` | 🚧 | POSIX getaddrinfo/getnameinfo on the general pool: lookup/lookupService/reverse, resolve4/resolve6 (ttl), promises variants + config helpers, Resolver/promises.Resolver, result ordering and error mapping. MX/TXT/SRV/etc report ENOSYS |
| `fs` + 8-thread I/O pool | ✅ | dedicated 8-worker pool: read/write/append/stat/lstat/mkdir/readdir/**recursive readdir**/opendir+Dir, Dirent parentPath/path, unlink/rename/rm/rmdir, access/realpath, fd APIs, symlink/readlink/link, utimes/chown, cp, chmod/truncate/mkdtemp, statfs, glob/globSync/promises.glob, openAsBlob, FileHandle, fs/promises (AbortSignal), streams, watch |
| `net` | 🚧 | TCP sockets/servers on epoll (connect/bind/listen/accept/read/write/close, keep-alive/no-delay, timeouts, readyState/resetAndDestroy/destroySoon, counters/pending, connect AbortSignal, **server.maxConnections**), connection APIs and BlockList. IPC-over-socket helpers remain |
| `dgram` | 🚧 | UDP sockets on epoll: bind/send/recvFrom/message/rinfo, broadcast/TTL/multicast membership/loopback, buffer sizes, **connect/disconnect/remoteAddress and connected send**, close. Source-specific multicast remains |
| llhttp | ✅ built | local static llhttp 9.5.0 library staged to build/llhttp (HTTP server parser dependency) |
| `http` | 🚧 | server: llhttp + net (http.Server, IncomingMessage, ServerResponse, chunked/Content-Length, keep-alive/pipelining, idle keep-alive timeout, malformed 400); client: OkHttp via JNI (http.request/get, buffered request/response, headers); http.Agent behaviour, streaming request bodies and http2 pending |
| `https` | 🚧 | client through OkHttp (TLS handled by the JVM); https.createServer not implemented (server side is HTTP/1.1 llhttp only) |
| `tls` | 🚧 | JNI/JSSE TLS client+server, TLS sockets, ALPN, session info/cipher/protocol, peer certificate fields, **getCertificate local cert**, createSecureContext/secureContext, rejectUnauthorized, Android API 26 ALPN fallbacks. Custom CA chains remain |
| OkHttp bridge | ✅ | Java HttpBridge on OkHttp's dispatcher with daemon threads; results posted to the loop thread through jsrt_loop_post_threadsafe; runtime exit is not blocked |
| sqlite amalgamation build | ✅ | local, out-of-tree; static lib + headers |
| ada amalgamation build | ✅ | local singleheader generation; static lib + headers |
| `zlib` | ✅ | zlib/gzip/raw deflate, brotli and zstd compression/decompression (sync + callback + promises); asynchronous work and streams use the general 2-thread pool; levels/options; Node-style ERR_ZLIB_ERROR; buffered stream factories (createGzip/createBrotliCompress/createZstdCompress/...) |
| `zlib/iter` | ✅ | runtime iterable helpers (gzip/gunzip/deflate/inflate/brotli/zstd) consuming async iterables through node:zlib |
| `zstd`, `brotli` dependencies | ✅ | vendored sources built as lib/zstd and lib/brotli (portable C, no asm) and linked into node:zlib |
| `global` | ✅ | EventTarget/Event, AbortController/Signal, Blob/File, structuredClone, atob/btoa, DOMException, Error.prepareStackTrace/CallSite and captureStackTrace, Fetch API (Headers/Request/Response/FormData/fetch, **streaming bodies**), WebSocket/EventSource, MessageEvent/CloseEvent, CompressionStream/DecompressionStream, Crypto, navigator, Node globals lazily wired |
| `crypto`, `webcrypto`, `tls` | 🚧 | JNI/JCE + JSSE (no bundled libssl): hashes/HMAC/random/PBKDF2/HKDF, AES-CBC/GCM/CTR/KW, RSA sign/OAEP/PSS, ECDSA P1363, ECDH, KeyObject/X509/JWK, WebCrypto, TLS client+server with ALPN; custom CA chains remain |
| `child_process` | 🚧 | spawn/exec/execFile/fork approximation via JNI Runtime.exec, streams, signal/abort, exit polling, **epoll-based local IPC (send/message/disconnect)**; cross-process fd passing remains |
| `sqlite` JS module | 🚧 | DatabaseSync/StatementSync, sourceSQL/location, custom scalar+aggregate functions, backup, async run/all on the general pool; load-extension remains |
| N-API + uv shim | 🚧 | N-API/uv API surface over the runtime and 2-thread pool; legacy V8 APIs intentionally omitted |
| `wasm` (wasm3) | 🚧 | WebAssembly.Module/Instance/Memory/Table/Global APIs on wasm3 without JIT; exported globals mutable, **mutable global imports propagate**, imported memory/table and WASI remain |
| worker threads | 🚧 | ShadowRealm-backed pseudo workers with MessageChannel/MessagePort/BroadcastChannel, fake SAB/Atomics; no real OS threads |
| `intl` (JNI) | 🚧 | Intl via Java stdlib, node:buffer.transcode, util.TextDecoder/TextEncoder, Temporal polyfill forwarding |
| `temporal` (polyfill) | ✅ | forwards the bundled @js-temporal/polyfill through node:temporal |
| Degraded stubs: diagnostics, inspector, perf hooks, `v8` | 🧪 | intentional pure-JS no-ops (mobile size/utility) |
| OkHttp single jar | ✅ | built from okhttp5 and staged in build/okhttp/lib |
| npm bundles (minimatch, acorn, temporal) | ✅ | bundled at build time into the runtime/JS modules |

## Round log

| Round | Outcome |
| --- | --- |
| 1 | Monorepo, 8 pinned submodules, host/Android build system, event loop with tests, qbc bootstrap pipeline, architecture docs. |
| 2 | General thread pool (2 workers, self-pipe, JNIEnv, shutdown), sqlite + ada local amalgamation with smoke tests, output variants for dev presets. |
| 3 | JNI runtime bridge + Java jar, JNI/N-API SDK headers, loop keep-alive/fd ref semantics (fixes loop hanging on internal pipes), exception/rejection message formatting, host JVM test. |
| 4 | ShadowRealm: isolated realm contexts on the shared runtime, primitive evaluation, cross-realm error propagation, safe reclamation of realm contexts, 20-realm stress test. |
| 5 | Module system v1: bytecode CommonJS loader, resolution (relative/node_modules/package.json/index/extension), cache, circular deps, JSON modules, builtin registry, main-module API, 25-assertion test suite; shared qbc precompile CMake helper. |
| 6 | Builtin module architecture (CJS bytecode wrapper, generated registry) plus `events` and `path` subprojects; behavior cross-checked against Node.js; 43-assertion test suite. |
| 7 | `timers` (loop ref/unref, Timeout#refresh) and `process` (platform primitives, synchronous stdio, nextTick, exit code through JNI); per-context cleanup hooks; timer keep-alive semantics; tests for timers/process and JNI exit code. |
| 8 | `buffer` (encodings, views, numeric accessors, iterators) and `assert` (deep equality, throws/rejects); `jsrt_builtin_module` CMake helper; buffer/assert test suites. |
| 9 | Cold-start refactor: all builtin modules load lazily on first import (lazy providers + lazy global accessors for process/Buffer/timers), per-context provider lifecycle, laziness test suite; JNI startup unaffected. |
| 10 | Text modules: string_decoder, querystring, punycode and util; UTF-8 replacement handling aligned with Node (maximal subparts); text module test suite; all four verified against Node behavior. |
| 11 | `url` on ada (C++ bridge, WHATWG URL/URLSearchParams, helpers) and `console` (internal behaviour, lazy global); URL/console test suites; ada now exercised on both host and Android. |
| 12 | `os` (POSIX/Android primitives) and `domain` (legacy error domains); both lazy builtins with test suites. |
| 13 | `stream` core (Readable/Writable/Duplex/Transform/PassThrough, backpressure, encoding, async iterator, pipeline/finished); stream test suite. |
| 14 | `stream/promises`, `stream/consumers`, `stream/iter`; slash-capable builtin registry; read() chunk granularity aligned with Node. |
| 15 | Web Streams API (readable/writable/transform/text streams, queuing strategies, lazy globals) with its own test suite. |
| 16 | `vm` module: realm contexts, current-context/realm evaluation, sandbox copy-in/out, Script, compileFunction, timeout enforcement; 42-assertion test suite. |
| 17 | `fs` with its dedicated 8-thread I/O pool and core sync/callback/promises APIs; encodings, Stats/Dirent, error mapping, concurrent async I/O test suite. |
| 18 | fs completion: descriptor APIs, copyFile/chmod/truncate/mkdtemp, FileHandle and the `fs/promises` specifier; fd/async/promise test coverage. |
| 19 | `dns` (POSIX lookup/reverse/lookupService) on the general thread pool, promises API and error mapping; concurrent lookup tests. |
| 20 | `net` (TCP client/server) on POSIX sockets + epoll with independent read/write pending state, half-close semantics and echo/concurrency/refused-error tests. |
| 21 | `dgram` (UDP bind/send/recv, implicit bind, rinfo) and the llhttp static library build staged for the HTTP server side. |
| 22 | `http` server: llhttp parser bridge (incremental feed, pipelined consumption), http.Server/IncomingMessage/ServerResponse, chunked + content-length responses, keep-alive/pipelining and malformed-request handling; raw-socket server test suite. |
| 23 | Java platform layer: bundled OkHttp single jar, JNIEnv helpers, JsRuntime.runMain(); `crypto` (JCA hash/HMAC/random/PBKDF2, async pool) and `webcrypto` (digest/getRandomValues/randomUUID); crypto verified under the JVM. |
| 24 | HTTP client through OkHttp/JNI (Java HttpBridge, cross-thread result delivery on the loop), `https` client wrapper, http keep-alive idle timeout/close lifecycle; JVM end-to-end GET/POST test. |
| 25 | `worker_threads` pseudo implementation on ShadowRealm (Worker/MessageChannel/ports, message queueing), SharedArrayBuffer/Atomics availability (QuickJS CONFIG_ATOMICS + single-threaded fallbacks), GitHub repository/CI/release workflow with yyyymmdd-iii tags. |
| 26 | LGPL-3.0 license, GitHub release/CI fixes (runner SDK NDK, javac classpath), degraded stubs (diagnostic_channel/inspector/perf_hooks/v8) and the `global` module (EventTarget, Abort*, Blob/File, atob/btoa, structuredClone, lazy URL globals). |
| 27 | First public releases (20261209-001/002) with verified Android arm64-v8a/x86_64 runtimes, OkHttp jar and checksums; `readline`/`tty` degraded modules; Maven mirror fallback + Actions cache for rate-limit resilience. |
| 28 | Automatic `yyyymmdd-iii` tag generation on main pushes, release dispatch, top-level `metadata.json` generation/commit/asset; verified release 20261209-003 end-to-end. |
| 29 | `intl` subproject through JNI: Intl built-ins, util.TextDecoder/TextEncoder and buffer.transcode backed by Java/ART CLDR + charsets; UTF-16 string marshalling; JVM test coverage. |
| 30 | Release size minimisation: Android `libjsruntime.so` stripped with the NDK llvm-strip (15.8 MB → 2.5 MB arm64, 2.6 MB x86_64), JNI exports preserved; release workflow rejects unstripped libraries; verified via auto release 20261209-004. |
| 31 | npm dependency bundles (minimatch/acorn/@js-temporal/polyfill via esbuild) with CI caching, `temporal` subproject forwarding the polyfill, and Intl `formatToParts`/era formatting to make Temporal time-zone math work through JNI. |
| 32 | Release notes now use the tagged commit message (verified on 20261209-008); `node:sqlite` subproject with synchronous and general-thread-pool asynchronous APIs, blobs/parameters and error mapping. |
| 33 | `zstd`/`brotli` vendored builds and `node:zlib` (zlib/gzip/raw/brotli/zstd sync+async, promises, buffered streams) with `zlib/iter`; thread-pool async and stream/iter test coverage. |
| 34 | `wasm3` vendored interpreter + `node:wasm` WebAssembly API (validate/compile/instantiate, scalar function calls, linear memory, error classes, lazy global); imports/tables/globals pending. |
| 35 | `node:child_process` through JNI `Runtime.exec()` (spawn/exec/execFile, streams, process lifecycle, thread-pool I/O); JVM end-to-end spawn/stdin/exec test. |
| 36 | `napi` subproject: N-API subset, `.node` addon loading, callback/scopes/error handling, async work and a uv_queue_work shim on the general pool; C test addon loaded through the module system. |
| 37 | `async_hooks`/`async_context` modules (AsyncResource/AsyncLocalStorage, hooks) and child_process exit detection moved to epoll-timer polling so no thread-pool wait is blocked; IPC entry points report ERR_IPC_NOT_SUPPORTED. |
| 38 | `crypto` expansion through Java JCE: AES-CBC streaming, AES-GCM with auth tag, RSA key generation and sign/verify (PEM), getCiphers; JVM tests with AES vectors and RSA round trips. |
| 39 | `tls` client through Java JSSE: TLSSocket (connect/secureConnect/data/close), SNI, trust-all option, peer certificate, async handshake/write and polled reads; JVM test with a local self-signed echo server. |
| 40 | fs streams (createReadStream/createWriteStream) and fs.watch via inotify + the event loop, with async-iteration and change-event tests. |
| 41 | Module system: TypeScript type stripping via bundled acorn-typescript (AST range blanking) and `.wasm` imports through the WebAssembly API; tests for typed modules and wasm exports/memory. |
| 42 | Module system ESM support: `.mjs` (and typed ESM) parsed with acorn and rewritten to CommonJS imports/exports, dynamic import, import.meta; tests for default/named/re-export/export-star/dynamic imports. |
| 43 | Vendored nghttp2 build and `node:http2` h2c server (session per socket, epoll-driven), request/response and stream APIs; end-to-end test through curl --http2-prior-knowledge. |
| 44 | ES modules execute through QuickJS' native module compiler/linker with a runtime-provided loader (builtin exports preloaded outside resolution, import.meta, dynamic import); the acorn-to-CJS transform is no longer used for .mjs. |
| 45 | QuickJS' module resolver is replaced with an always-empty implementation: the runtime pre-evaluates the static dependency graph and pre-registers builtin C modules before evaluation, decoupling import resolution from QuickJS. |
| 46 | ESM interop: package.json `"type":"module"` detection for `.js`, CJS modules exposed to ESM as C modules with named/default exports, and hidden helpers for module classification/loading; tests for both paths. |
| 47 | N-API classes/wrapping: napi_define_class (methods, getters, static properties), constructor magic with runtime-created instances, napi_wrap/unwrap/remove_wrap with GC finalizers, externals and references; addon test exercises a Counter class. |
| 48 | WebCrypto key APIs on top of the JNI crypto backends: AES-GCM encrypt/decrypt, HMAC/RSA sign/verify, generateKey/importKey/exportKey and PBKDF2 derivation; JVM tests exercise AES-GCM, HMAC and RSA. |
| 49 | process.stdin is a real Readable fed by an epoll-watched fd, and POSIX signals are delivered through a self-pipe (epoll) with Node-style default actions; process.kill added; tests cover pipe stdin and SIGUSR1 delivery. |
| 50 | fs residual APIs completed: symlink/readlink/link, utimes/lutimes, chown/lchown/fchown, fchmod/ftruncate (sync + IO-pool async + promises); tests for links, timestamps, fd metadata and truncation. |
| 51 | TLS server support: Java SSLServerSocket bridge (PEM cert/key), tls.createServer with accept loop and secureConnection events, sharing the TLSSocket implementation; JVM test connects a client and echoes through the server. |
| 52 | https.createServer built by composing the TLS server with the llhttp HTTP server (serverFactory hook); JVM test performs a real TLS request and validates the HTTP response. |
| 53 | async_hooks integration for timers and process.nextTick: init/before/after/destroy events, execution ids and AsyncLocalStorage propagation across asynchronous resources; tests cover timer events and ALS store restoration. |
| 54 | HTTP/2 client API (`http2.connect`, session.request, ClientHttp2Stream response/data/end) over the OkHttp transport; JVM test exercises request/response through a local server. |
| 55 | HTTP/2 over TLS: createSecureServer (TLS server with ALPN h2 + nghttp2), ALPN protocols plumbed through the JNI TLS server, OkHttp insecure client option, and an end-to-end HTTP/2-over-TLS test. |
| 56 | fs.statfs (sync/async/promises) and fs.watchFile/unwatchFile (polled StatWatcher with change events); tests cover statfs values and watchFile size changes. |
| 57 | Recursive fs.watch: per-directory inotify watches, automatic watches for newly created subdirectories and root-relative event names; test writes into a nested directory. |
| 58 | napi_define_properties and threadsafe functions (napi_create/call/acquire/release, loop-thread dispatch); addon test calls the TSFN from a real pthread and checks JS values/cleanup. |
| 59 | CommonJS package.json `exports` maps: conditional targets, explicit subpaths, wildcard patterns and ERR_PACKAGE_PATH_NOT_EXPORTED for unexported subpaths; tests cover all three resolution forms. |
| 60 | Top-level await semantics for require(): ESM evaluation promises are inspected and pending modules raise ERR_REQUIRE_ASYNC_MODULE (ESM dependency pre-evaluation still proceeds); test covers a TLA module required from CJS. |
| 61 | async_hooks integration for fs callback APIs: FSREQ resources wrap settle() callbacks with init/before/after/destroy and ALS restoration; tested through fs.stat. |
| 62 | async_hooks integration for dns callback APIs: DNSREQ resources around lookup/reverse/resolve callbacks with the same lifecycle and ALS restoration; tested through dns.lookup. |
| 63 | async_hooks integration for net sockets: TCPWRAP/TCPSERVERWRAP resources with listener wrapping (before/after around user callbacks) and destroy on socket/server close; tested through a connect/echo/close flow. |
| 64 | CommonJS package.json `imports` maps: `#` specifiers with conditional targets, wildcard patterns and ERR_PACKAGE_IMPORT_NOT_DEFINED; tests cover direct and wildcard imports. |
| 65 | ESM bare package imports: scanner resolves bare specifiers through the CJS resolver, records per-parent aliases and normalizes module names with QuickJS's allocator; tests import a CJS package from ESM. |
| 66 | import.meta additions: dirname and resolve() (file:// URL) backed by the runtime resolver; tests check both fields from an ESM module. |
| 67 | Size optimisation: Android RelWithDebInfo builds use -Os before symbol stripping; arm64 drops from 6.29 MB to 5.59 MB and x86_64 from 6.67 MB to 5.69 MB. |
| 68 | Buffer completeness: UIntLE/BE and IntLE/BE variable-width accessors, BigInt64/BigUInt64 read/write and swap16/32/64; tests cover endianness, BigInt round trips and in-place swaps. |
| 69 | crypto/webcrypto ECDSA: EC key generation for P-256/384/521 (crypto.generateKeyPairSync('ec') and subtle.generateKey), EC key import and sign/verify through Java signatures; JVM tests cover both APIs. |
| 70 | RSA-OAEP: crypto.publicEncrypt/privateDecrypt and WebCrypto RSA-OAEP generateKey/encrypt/decrypt through java.security Cipher (OAEP SHA-256); JVM tests cover both APIs. |
| 71 | crypto KeyObject: createSecretKey/createPrivateKey/createPublicKey with export/equals, accepted by HMAC, ciphers, sign/verify and RSA-OAEP; fixed a duplicate toBuffer definition that bypassed KeyObject handling; JVM tests cover object-based signing and AES. |
| 72 | WebAssembly host function imports: wasm import/type sections are parsed in JS, signatures mapped to wasm3 format, and raw calls bridge into JS callbacks (i32/i64/f32/f64); missing imports raise LinkError. Tests multiply through an imported function. |
| 73 | FileHandle completion: readFile/writeFile/appendFile/truncate/chmod/chown/utimes/sync/createReadStream/createWriteStream plus a futimes native op; tests cover fd-based reads, metadata, timestamps and streaming. |
| 74 | WebAssembly.Global and imported immutable globals: import section value/mutability parsing, Global class with valueOf/immutability checks and m3_LinkGlobal binding; test reads an imported i32 global. |
| 75 | WebCrypto symmetric JWK: importKey/exportKey for oct keys (AES-GCM/HMAC) with base64url material; JVM test round-trips an AES-GCM key through JWK. |
| 76 | WebCrypto RSA/EC JWK: Java JWK<->PEM conversion (RSA CRT fields, EC coordinates with private-key public-point derivation) wired through crypto.jwkExport/jwkImport; JVM tests sign/verify after JWK round trips for RSA and EC. |
| 77 | HTTP server upgrade events: llhttp upgrade flag surfaces as parsed.upgrade, the server emits upgrade(request, socket, head) and stops HTTP parsing so protocols like WebSocket can take over; test performs a raw upgrade handshake and echo. |
| 78 | HTTP client response trailers: OkHttp response.trailers() is marshalled through JNI into ClientResponse.trailers/rawTrailers; JVM test reads a chunked response trailer. |
| 79 | HTTP server response trailers: ServerResponse.addTrailers emits trailer headers after the final chunk; raw test verifies the chunked trailer bytes. |
| 80 | crypto random utilities: randomFill/randomFillSync, randomInt (sync/callback), randomUUID and generateKey/generateKeySync (AES/HMAC KeyObject); JVM test covers each API. |
| 81 | crypto HKDF: hkdfSync/hkdf implemented over HMAC extract/expand and validated against the RFC 5869 SHA-256 test vector (sync and callback). |
| 82 | Web Streams tee() and ReadableStream.from(): two-branch tee with backpressure/cancel handling and iterable-to-stream construction; tests consume both branches and a from() stream. |
| 83 | Web Streams BYOB reader: getReader({mode:'byob'}) with Uint8Array views and leftover buffering when a view is smaller than the queued chunk; test reads a 4-byte chunk through 2+2 views. |
| 84 | Readable flowing-mode fix: after draining buffered chunks the stream now issues another _read instead of stalling, so data-listener consumers reach end; regression test uses a FileHandle read stream with data events. |
| 85 | node:module builtin: builtinModules/isBuiltin/createRequire (file:// URLs, resolve, builtin + filesystem targets)/Module/syncBuiltinESMExports, registered from the module subproject; tests cover builtin identity and createRequire relative loading. |
| 86 | structuredClone transfer lists: ArrayBuffers in options.transfer are snapshotted, shared through cloning (views keep offsets) and detached afterwards; tests cover buffer and typed-array-view transfers. |
| 87 | util.parseArgs: strict option parsing with string/boolean types, short options, multiple values, --no- negation, positionals and tokens; dedicated test covers each behaviour (fixed a missing return for boolean options). |
| 88 | Web Streams byte controllers: type:'bytes' sources get controller.byobRequest with view/respond, BYOB reads resolve directly from the request, and close/error settle pending requests; test writes two bytes through respond(). |
| 89 | util.parseEnv and process.loadEnvFile: .env parsing (comments, export prefix, quotes/inline comments) and loading into process.env; tests cover both. |
| 90 | child_process.fork approximated with spawn per spec: execPath/execArgv overrides, module path as first argument and IPC stdio slot stripped; JVM test forks /bin/echo through the JNI spawn path. |
| 91 | events statics: getEventListeners/listenerCount/getMaxListeners, events.on async iterator, errorMonitor/captureRejectionSymbol and addAbortListener; dedicated modules.events test covers each helper. |
| 92 | Dynamic import() from CommonJS: CJS sources are scanned for literal import() specifiers before execution and their targets preloaded (ESM via the native loader, CJS via the internal require), which also enables CJS dynamic imports of top-level-await modules; test covers a TLA target. |
| 93 | worker_threads messaging surface: BroadcastChannel (same-name in-process fan-out) and lazy global MessageChannel/MessagePort/BroadcastChannel; tests cover broadcast delivery and global availability. |
| 94 | Global completeness: queueMicrotask, lazy performance (perf_hooks), crypto (webcrypto module) and navigator (userAgent/platform/hardwareConcurrency/language) globals; tests cover existence and microtask execution (fixed the performance getter returning the whole module). |
| 95 | WebAssembly.Module.imports/exports: import/export sections are parsed into {module,name,kind} descriptors; tests check function/memory descriptors of the sample modules. |
| 96 | ESM cycle handling: the scanner tracks the in-progress module stack and raises ERR_ESM_CYCLE_NOT_SUPPORTED instead of failing with a cryptic "not preloaded" error; test covers a two-module cycle. |
| 97 | os.constants completion: errno (Linux values), priority and dlopen maps alongside signals; tests check representative entries. |
| 98 | dgram socket options: broadcast, TTL, multicast TTL/loopback/interface, add/dropMembership (IPv4) and send/recv buffer sizes wired to POSIX setsockopt; tests cover the setters and IPv4 membership. |
| 99 | TLS ALPN: client connect passes ALPNProtocols into SSLParameters and exposes socket.alpnProtocol (client and accepted server sockets); JVM test negotiates h2 between a TLS server and client. |
| 100 | fs.opendir/Dir: sync/callback/promises constructors, readSync/read/close and async iteration over Dirent entries; tests cover sync read and promise iteration. |
| 101 | Node/Web stream conversions: Readable.from, Readable.fromWeb/toWeb and Writable.fromWeb/toWeb; tests round-trip data through both directions. |
| 102 | node:module fixes: builtinModules now lists Node-style names (no node: prefix, includes subpaths such as fs/promises) and module.stripTypeScriptTypes uses the bundled TS stripper; tests cover both. |
| 103 | node:readline/promises: Promise-based Interface wrapper (question returns a Promise) registered alongside node:readline from the readline component; test checks the exports/question Promise. |
| 104 | Buffer helpers: isAscii/isUtf8 validators and module-level atob/btoa exports (plus Buffer.atob/btoa); tests cover validators and base64 helpers. |
| 105 | Legacy url APIs: url.parse (fields + query parsing), url.format, url.resolve and url.resolveObject; tests cover field extraction, formatting and relative resolution. |
| 106 | process.cpuUsage/resourceUsage: getrusage-backed user/system CPU usage (with delta form) and full resource usage fields; tests cover both APIs. |
| 107 | zlib.crc32: native crc32 over Buffer/string/ArrayBuffer with an optional previous value; test checks the CRC of "hello". |
| 108 | sqlite metadata APIs: StatementSync.columns()/expandedSQL and DatabaseSync.location()/isTransaction (sqlite3 column metadata + autocommit state); tests cover columns, expanded SQL and transaction state. |
| 109 | util system error helpers: getSystemErrorName/getSystemErrorMessage/getSystemErrorMap backed by the os errno table and message map; tests cover ENOENT. |
| 110 | stream/iter helpers: filter, reduce, toArray, forEach, flatMap, take, drop, some, every and find over async-iterable streams; tests cover the collection helpers. |
| 111 | stream/consumers.blob: consume a readable stream into a global Blob (size/text) instead of rejecting with ERR_METHOD_NOT_IMPLEMENTED; test covers size and text. |
| 112 | Buffer constants and copyBytesFrom: Buffer.constants (MAX_LENGTH/MAX_STRING_LENGTH) and Buffer.copyBytesFrom(view, offset, length); tests cover constants and a copied view slice. |
| 113 | tty.WriteStream helpers: getWindowSize/getColorDepth/hasColors with Android non-TTY semantics; test covers window size and color capability. |
| 114 | assert.partialDeepStrictEqual: recursive subset comparison for objects/arrays/Maps/Sets/Date/RegExp/Error with operator-tagged AssertionError; tests cover success and mismatch. |
| 115 | crypto.generateKeyPair (async): callback form over the RSA/EC generators returning public/private keys; JVM test signs/verifies with the generated pair. |
| 116 | WebCrypto wrapKey/unwrapKey: export+encrypt and decrypt+import for wrapped keys; JVM test wraps an AES-GCM key with another AES-GCM key and uses the unwrapped key. |
| 117 | net.Server connection APIs: tracked accepted sockets with getConnections(callback), closeAllConnections and closeIdleConnections; tests check the initial connection count and API presence. |
| 118 | HTTP server connection APIs: getConnections(callback), closeAllConnections and closeIdleConnections over the tracked connection states; test checks the initial count and APIs. |
| 119 | TLS session info: Java SSLSession protocol/cipher exposed through native.sessionInfo, powering TLSSocket.getProtocol/getCipher (with certificate fallback); JVM test checks both. |
| 120 | TLS peer certificate details: serialNumber and colonless fingerprint256 added to getPeerCertificate (subject/issuer/SHA-256 fingerprint/validity/protocol already present); JVM test checks both new fields. |
| 121 | process.memoryUsage: real RSS from /proc/self/statm and QuickJS heapTotal/heapUsed/arrayBuffers (memoryUsage.rss too); tests verify positive values and heapUsed <= heapTotal. |
| 122 | crypto prime helpers: generatePrime(Sync) through Java BigInteger.probablePrime and checkPrime(Sync) via isProbablePrime; toBuffer now accepts ArrayBuffer so generated primes validate directly; JVM tests cover sync/async generation and composites. |
| 123 | crypto.webcrypto/getRandomValues: lazy getters backed by node:webcrypto with setters so webcrypto's own initialization assignments work; JVM test checks webcrypto.subtle and getRandomValues. |
| 124 | globalThis.crypto: lazy WebCrypto-backed global (Node 19+ behaviour) with a setter, keeping startup lazy; JVM test checks the global and its subtle object. |
| 125 | AES-CTR: generic JNI cipherInit (AES/CTR/NoPadding) and crypto/webcrypto AES-CTR key generation, import and encrypt/decrypt; global DOMException added with a webcrypto-local fallback; JVM test covers raw ciphers and WebCrypto CTR. |
| 126 | WebCrypto AES-CBC: encrypt/decrypt through crypto.createCipheriv/Decipheriv with PKCS padding; JVM test round-trips a CBC payload. |
| 127 | crypto.createSign/createVerify: streaming signature helpers (update/sign/verify with encodings); JVM test signs staged updates and verifies them. |
| 128 | WebAssembly.Table exports: parse export/element sections and expose read-only Table objects (length/get) whose entries resolve exported functions; test calls a function fetched through the table. |
| 129 | Size optimisation: Android builds also drop unwind tables (-fno-unwind-tables -fno-asynchronous-unwind-tables); stripped arm64 shrinks from 5,689,768 to 5,345,912 bytes and x86_64 from 5,781,416 to 5,507,240 bytes. |
| 130 | crypto.generateKeyPairSync returns KeyObjects (publicKey/privateKey with type/export), matching Node; WebCrypto RSA/ECDSA generation adapts via export() and ensure*Key accept KeyObject material; JVM test checks types/export. |
| 131 | crypto.X509Certificate: Java CertificateFactory parsing exposes subject/issuer/validity/serial/fingerprints/raw DER/publicKey KeyObject; JVM test parses the TLS test certificate. |
| 132 | ART API>=26 hardening: ALPN calls (setApplicationProtocols/getApplicationProtocol) are wrapped with Throwable fallbacks so API 26-28 devices keep TLS/HTTP1.1 working instead of hitting missing methods. |
| 133 | crypto.createECDH: Java ECDH key agreement with raw uncompressed public keys and private scalars; JS ECDH generateKeys/getPublicKey/getPrivateKey/computeSecret; JVM test exchanges secrets between two P-256 peers. |
| 134 | async_hooks promise init: vendored QuickJS gains a promise-creation hook (JS_SetPromiseHook), bridged through async_hooks C to emit PROMISE init resources lazily when a hook listens; async tests check promise resources. |
| 135 | Promise hook reproducibility + promiseResolve: vendored-engine change stored as patches/quickjs-promise-hook.patch applied idempotently at configure time, and the engine now reports resolution (event 1) so async_hooks emits promiseResolve; tests cover init and resolve. |
| 136 | Promise `.then` before/after: while promise tracking is active, Promise.prototype.then handlers are wrapped to enter/leave the derived promise's async resource (ALS restoration included), and the patch is removed when hooks disable; tests cover before/after phases. |
| 137 | child_process sync APIs: spawnSync/execSync/execFileSync via a JNI Runtime.exec runner with concurrent stdout/stderr draining, env/cwd/input and Node-shaped results; JVM tests cover echo, exit status/stderr and exec/execFile. |
| 138 | HTTP writeEarlyHints: sends a 103 Early Hints response with Link headers before the final response; raw-socket test checks the interim and final responses. |
