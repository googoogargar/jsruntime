# Conventions

The project is long-lived; these rules exist so the codebase stays uniform as
subprojects are added round after round.

## Repository hygiene

- `3rdParty/` contains git submodules only. Never edit files there; patches go
  through build-system steps or upstream.
- One subproject per path: sources under `src/<name>/`, build system under
  `lib/<name>/`. Nothing but build products in `build/`.
- Generated files (amalgamations, bytecode) are build outputs, never committed.
- Every new dependency must be recorded in [dependencies.md](dependencies.md)
  and added as a submodule with a pinned release.
- Keep `docs/` current. Architecture changes land together with the document
  change.

## C / C++

- C11 for the core and `extern "C"` modules; C++20 where a dependency or the JNI
  wrapper genuinely needs it. Do not mix dialects within one component.
- Prefix every public symbol with `jsrt_`, internal static helpers with a short
  component-local prefix or none. Types: `jsrt_foo_t`; enums: `JSRT_FOO`.
- Formatting: 4-space indent? No — **2 spaces**, 80 columns, braces on the same
  line, `/* */` for comments. `clang-format` config will be added when the first
  large C++ component lands.
- Every exported function is declared in a header that documents ownership,
  thread affinity and error behaviour. Owned pointers out of an API are freed
  with the matching `_free`/`_destroy` function of the same module.
- Errors: functions return `int`/`jsrt_status`; never abort on user input.
  Allocation failures are propagated, not ignored. `errno` is captured
  immediately after the failing call.
- Threading: only the loop thread touches `JSContext`. State shared with worker
  threads is either immutable after creation or protected by a mutex; results
  cross threads in plain data structs, posted with
  `jsrt_loop_post_threadsafe()`.
- JNI code caches `JNIEnv` per thread and checks exceptions after every call
  that can throw.

## JavaScript

- `"use strict"` in every file; no implicit globals.
- Use `const`/`let`, arrow functions and template literals; avoid
  prototype-patching shared built-ins.
- Node.js compatibility is defined by observable behaviour: error codes,
  argument validation order, callback timing and property descriptors matter.
- Bootstrap/module sources live in `src/<name>/js/`, are bundled/precompiled at
  build time, and must not use syntax QuickJS cannot compile.
- Everything installed on `globalThis` by the runtime is non-enumerable and
  configurable unless imitating a Node.js global.

## Tests

- Each behaviour change comes with a test. Native tests live in `tests/<area>/`
  and are registered with CTest.
- Host tests are the primary correctness gate; Android builds must at least
  compile and link.
- Tests use real files/sockets in `mkdtemp` directories or loopback ports, and
  clean up after themselves.
- A test name states the behaviour it verifies ("nextTick runs before
  microtasks"), not the implementation detail.

## Build system

- Every component starts with `jsrt_component(<name>)`; products land in
  `build/<name>/{bin,include,lib}` (plus the ABI segment on Android).
- Third-party code is compiled with warnings disabled (`-w`); first-party code
  uses `jsrt_c_options` / `jsrt_cxx_options`.
- Public headers are staged with `jsrt_stage_headers`.
- No network access during a build. Everything needed is either in
  `3rdParty/`, in `npm/` or produced by a previous build step.

## Commits

- Conventional-commit style subject: `feat(runtime): ...`, `fix(events): ...`,
  `build(cmake): ...`, `docs: ...`, `test(fs): ...`, `chore(deps): ...`.
- One logical change per commit; submodule updates are separate commits with the
  old → new pin in the message.
- The working tree must build and pass `tools/test.sh` before a commit.
