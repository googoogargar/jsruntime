# Third-party dependencies

All non-npm third-party dependencies are git submodules under `3rdParty/`,
checked out to their latest release (release branch or release-tag commit) and
pinned by the superproject gitlink. Their build systems live in `lib/<name>/`
and never modify the upstream sources.

| Dependency | Upstream | Pin | Commit | License | Build |
| --- | --- | --- | --- | --- | --- |
| quickjs | [bellard/quickjs](https://github.com/bellard/quickjs) | `master` @ release 2026-06-04 | `1febd3c3` | MIT | `lib/quickjs` |
| sqlite | [sqlite/sqlite](https://github.com/sqlite/sqlite) | `version-3.55.0` | `65ceee7c` | Public domain | `lib/sqlite` (local amalgamation) |
| llhttp | [nodejs/llhttp](https://github.com/nodejs/llhttp) | `release/v9.5.0` | `ef74aca5` | MIT | `lib/llhttp` |
| nghttp2 | [nghttp2/nghttp2](https://github.com/nghttp2/nghttp2) | `v1.71.0` | `80dcb814` | MIT | `lib/nghttp2` |
| ada-url | [ada-url/ada](https://github.com/ada-url/ada) | `v4.1.1` | `75f282df` | Apache-2.0 / MIT | `lib/ada` (local amalgamation) |
| WAMR | [bytecodealliance/wasm-micro-runtime](https://github.com/bytecodealliance/wasm-micro-runtime) | `WAMR-2.4.6` | `0fa42119` | Apache-2.0 WITH LLVM-exception | `lib/wamr` |
| zstd | [facebook/zstd](https://github.com/facebook/zstd) | `release` (v1.6.0) | `916e8e70` | BSD-3-Clause / GPL-2.0 | `lib/zstd` |
| brotli | [google/brotli](https://github.com/google/brotli) | `v1.2.1` | `db24a98a` | MIT | `lib/brotli` |
| node-api-headers | [nodejs/node-api-headers](https://github.com/nodejs/node-api-headers) | `v1.9.0` | `8d0ef96a` | MIT | staged into the SDK include dir |

## Policies

- **Latest release**: the gitlink points at the commit of the latest release
  tag, or at the tip of the upstream release branch when that branch is the
  canonical release line (`llhttp`, `zstd`). `tools/deps/sync-submodules.sh`
  records and verifies the pins.
- **Local amalgamation**: `sqlite` and `ada-url` are consumed from their original
  repositories and amalgamated locally by their own build systems. We do not
  download prebuilt amalgamation artifacts. Generated files stay in the
  component build tree (`build/<name>/gen/`); upstream sources remain untouched
  (sqlite's Makefile writes into its own tree, so the build copies the required
  source set into the build tree first).
- **No editing upstream**: patches must be applied through the build system or
  upstreamed; `3rdParty/` is read-only.
- **Disk-footprint budget**: only the sources actually needed for the runtime
  are compiled. QuickJS is built without Temporal/Intl data; TLS and ICU are not
  bundled at all.
- **System libraries**: only `libpthread` and `libz` are linked in addition to
  libc/libm/libdl. Everything else is static code inside `libjsruntime.so`.

## Pending dependency integrations

| Dependency | Status | Notes |
| --- | --- | --- |
| sqlite | ✅ built | local amalgamation (configure + make out of tree, host tools), `-DSQLITE_THREADSAFE=1 -DSQLITE_OMIT_LOAD_EXTENSION` |
| ada-url | ✅ in use | local `singleheader/amalgamate.py`; C++20 static lib powering the WHATWG `url` module (parse/components/setters) |
| node-api-headers | ✅ shipped | `node_api.h`, `node_api_types.h`, `js_native_api*.h` staged into `build/runtime/include` (N-API implementation itself lands with the `napi` subproject) |
| llhttp | planned (networking milestone) | server-side HTTP parsing |
| nghttp2 | planned (networking milestone) | HTTP/2 server |
| WAMR | planned (ecosystem milestone) | classic interpreter only, reference types, no JIT/AOT |
| zstd | planned (platform services) | zlib/iter streams |
| brotli | planned (platform services) | zlib/iter streams |

## npm dependencies (bundled at build time)

| Package | Used by | Bundling |
| --- | --- | --- |
| `minimatch` | module resolution / fs globs | rollup into one JS bundle → qbc |
| `acorn` | parser for TS type stripping fallback | rollup bundle → qbc |
| `@js-temporal/polyfill` | Temporal subproject | rollup bundle → qbc |

Packages are pinned in `npm/package-lock.json`; the build runs the bundler and
precompiles the result with `qjsc`. `node_modules/` is never committed.

## Java dependency (single jar)

| Dependency | Used by | Packaging |
| --- | --- | --- |
| OkHttp 5 (+ Okio, Kotlin stdlib) | `http`/`https`/`http2` client | single jar `build/okhttp/lib/okhttp-bundle.jar`, produced at build time |

| zstd | ✅ built | vendored `lib/common|compress|decompress` sources, portable C (ZSTD_DISABLE_ASM) → `libjsrt_zstd.a` |
| brotli | ✅ built | vendored `c/common|enc|dec` sources → `libjsrt_brotli.a`, linked into `node:zlib` |

| WAMR | ✅ built | vendored interpreter + reference types, no JIT/AOT/WASI; build-time stack-guard patch → `libjsrt_wamr.a`, linked into `node:wasm` |

| node-api-headers | ✅ used | public headers for building N-API addons; the runtime implements the N-API subset and exports it for `.node` modules |

| nghttp2 | ✅ built | vendored `lib/*.c` with a generated nghttp2ver.h (1.64.0) → `libjsrt_nghttp2.a`, linked into `node:http2` |
