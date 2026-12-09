# node:acorn_typescript builtin module (bundled acorn parser + TS plugin).
include(BundleModule)
jsrt_bundle_module(acorn_typescript
  "${RUNTIME_ROOT_DIR}/build/npm/bundles/acorn_typescript.js")
